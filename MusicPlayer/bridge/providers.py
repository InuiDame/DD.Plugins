#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""在线音乐平台适配器（Python 标准库，无 pip 依赖）。

设计边界：
  - 只使用平台公开/账号有权访问的请求，不绕过 DRM、不解密受保护内容。
  - 搜索返回统一 Track；resolve() 把当前有权播放的音频下载到 cache/ 并返回本地路径。
  - 任何失败都返回空字符串 + 明确 hint，绝不假装能播。
  - http_get / http_post 是模块级函数，单测可替换成 mock，不依赖真实网络。
"""

from __future__ import annotations

import hashlib
import json
import re
import ssl
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any, Callable

# ---- 可注入的网络层（单测替换这两个函数即可，不发真实请求） ----
_SSL_CTX = ssl.create_default_context()
_SSL_CTX.check_hostname = False
_SSL_CTX.verify_mode = ssl.CERT_NONE
USER_AGENT = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120 Safari/537.36"


def http_get(url: str, headers: dict[str, str] | None = None, timeout: float = 10.0) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT, **(headers or {})})
    with urllib.request.urlopen(request, timeout=timeout, context=_SSL_CTX) as response:
        return response.read()


def http_post(
    url: str,
    data: dict[str, str],
    headers: dict[str, str] | None = None,
    timeout: float = 10.0,
) -> bytes:
    body = urllib.parse.urlencode(data).encode("utf-8")
    request = urllib.request.Request(
        url,
        data=body,
        headers={"User-Agent": USER_AGENT, "Content-Type": "application/x-www-form-urlencoded", **(headers or {})},
    )
    with urllib.request.urlopen(request, timeout=timeout, context=_SSL_CTX) as response:
        return response.read()


def parse_json(payload: bytes) -> dict[str, Any]:
    text = payload.decode("utf-8", "replace").strip()
    if text.startswith("{"):
        value = json.loads(text)
        return value if isinstance(value, dict) else {}
    # jsonp：callback({...})
    start, end = text.find("{"), text.rfind("}")
    if start >= 0 and end > start:
        value = json.loads(text[start : end + 1])
        return value if isinstance(value, dict) else {}
    return {}


def make_track(track_id: str, title: str, artist: str, source: str, **extra: Any) -> dict[str, Any]:
    track: dict[str, Any] = {"id": str(track_id), "title": title.strip(), "artist": artist.strip(), "source": source}
    track.update(extra)
    return track


class Cache:
    """把有权播放的音频下载到本地，供游戏侧 FMOD 播放。"""

    def __init__(self, root: Path) -> None:
        self.root = root
        self.root.mkdir(parents=True, exist_ok=True)

    def path_for(self, source: str, track_id: str, url: str) -> Path:
        key = hashlib.sha1(f"{source}|{track_id}|{url}".encode("utf-8")).hexdigest()[:24]
        suffix = Path(urllib.parse.urlparse(url).path).suffix.lower()
        if suffix not in {".mp3", ".m4a", ".aac", ".ogg", ".wav", ".flac"}:
            suffix = ".mp3"
        return self.root / f"{source}_{key}{suffix}"

    def fetch(
        self,
        source: str,
        track_id: str,
        url: str,
        get: Callable[..., bytes] = http_get,
        urls: list[str] | None = None,
        timeout: float = 15.0,
    ) -> str:
        """下载音频到本地。url 是主地址，urls 是等价备用地址（如 QQ 的多个 CDN host）。

        任一通道下载成功即落盘；全部失败才抛错。缓存按主地址命名，命中后不再联网。
        """
        if not url:
            return ""
        target = self.path_for(source, track_id, url)
        if target.is_file() and target.stat().st_size > 0:
            return str(target)
        referers = {
            "qq": "https://y.qq.com/",
            "apple": "https://music.apple.com/",
            "spotify": "https://open.spotify.com/",
        }
        default_referer = referers.get(source, "https://music.163.com/")

        # 备用下载方案：多个 CDN host 并行竞速，首个成功即返回。
        # 串行逐档尝试会把切歌拖成几十秒（每个 host 都可能超时）；并行后延迟取决于
        # 最快可用通道，同时天然实现「首个 host 被限制时自动换下一个」。
        # 注意 QQ 的 purl 必须携带签名查询，去掉查询的尝试对它无效，已移除。
        candidates = [url] + [u for u in (urls or []) if u and u != url]
        alt_ua = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/121 Safari/537.36"
        attempts: list[tuple[str, dict[str, str]]] = []
        seen_urls: set[str] = set()
        for candidate in candidates:
            if candidate in seen_urls:
                continue
            seen_urls.add(candidate)
            attempts.append((candidate, {"User-Agent": USER_AGENT, "Referer": default_referer}))
            if candidate.startswith("http://"):
                attempts.append(("https://" + candidate[len("http://"):],
                                 {"User-Agent": USER_AGENT, "Referer": default_referer}))
        attempts.append((url, {"User-Agent": alt_ua, "Referer": default_referer, "Accept": "*/*"}))

        # 总时长上限：无论多少通道，一次切歌的下载不会超过这个时间。
        deadline = time.monotonic() + max(timeout * 1.5, 24.0)
        success: list[bytes] = []
        errors: list[str] = []

        def try_one(candidate: str, headers: dict[str, str]) -> None:
            if time.monotonic() >= deadline or success:
                return
            try:
                remaining = max(1.0, min(timeout, deadline - time.monotonic()))
                payload = get(candidate, headers, remaining)
                if payload and len(payload) >= 1024:
                    success.append(payload)
                elif payload:
                    errors.append("音频下载内容过短")
            except Exception as exc:  # noqa: BLE001 - 单通道失败不影响其他通道
                errors.append(type(exc).__name__)

        pool = ThreadPoolExecutor(max_workers=min(8, max(1, len(attempts))))
        try:
            futures = [pool.submit(try_one, c, h) for c, h in attempts]
            while time.monotonic() < deadline and not success:
                if all(f.done() for f in futures):
                    break
                time.sleep(0.02)
        finally:
            # 不等待仍在跑的慢通道：它们超时后自行退出，不拖住切歌。
            pool.shutdown(wait=False, cancel_futures=True)
        if not success:
            raise RuntimeError(f"音频下载失败（含备用通道）: {errors[0] if errors else '下载总时长超限'}")
        # 缓存始终按主地址命名，保证路径稳定、可重复命中。
        target.write_bytes(success[0])
        return str(target)


class OnlineProvider:
    """在线平台共同接口；与 bridge.py 的 Provider 协议对齐。"""

    name = "base"
    config_key = "base"
    hint_text = "未配置。"

    def __init__(
        self,
        settings: dict[str, Any],
        favorites: set[str],
        cache: Cache,
        get: Callable[..., bytes] = http_get,
        post: Callable[..., bytes] = http_post,
    ) -> None:
        self.settings = settings
        self.favorites = favorites
        self.cache = cache
        self._get = get
        self._post = post
        self._token = ""
        self._last_error = ""
        self.account_info: dict[str, Any] = {}
        # 会员状态缓存：UI 线程每 1.5s 读 snapshot()，绝不能在那里发外网请求。
        # 首次同步拉取（有超时上限），之后 TTL 内读缓存，过期由后台线程刷新。
        self._vip_lock = threading.Lock()
        self._vip_cache: dict[str, Any] | None = None
        self._vip_cache_at = 0.0
        self._vip_refreshing = False

    # VIP 状态缓存有效期；后台刷新失败时保留旧值，避免 UI 读到空导致误判。
    VIP_CACHE_TTL_SEC = 300.0
    VIP_FETCH_TIMEOUT_SEC = 4.0

    def vip_status(self) -> dict[str, Any]:
        """线程安全读取会员状态：命中缓存立即返回，绝不阻塞 UI 线程。

        真正的网络请求只在首次调用或缓存过期时发生；过期刷新交给后台线程，
        当前调用先返回上一次的缓存值（没有则返回一个明确的“未知”占位）。
        """
        now = time.monotonic()
        with self._vip_lock:
            cached = self._vip_cache
            fresh = cached is not None and (now - self._vip_cache_at) < self.VIP_CACHE_TTL_SEC
            if fresh:
                return dict(cached)
            need_refresh = not self._vip_refreshing
            if need_refresh:
                self._vip_refreshing = True
        if need_refresh:
            self._spawn_vip_refresh()
        # 有旧值就先返回旧值（后台刷新），没有则同步短超时拉取一次。
        if cached is not None:
            return dict(cached)
        return self._vip_fetch_blocking()

    def _spawn_vip_refresh(self) -> None:
        def worker() -> None:
            try:
                result = self._fetch_vip_status()
            except Exception:  # noqa: BLE001 - 刷新失败保留旧缓存
                result = None
            with self._vip_lock:
                if result is not None:
                    self._vip_cache = result
                    self._vip_cache_at = time.monotonic()
                self._vip_refreshing = False

        try:
            threading.Thread(target=worker, daemon=True, name=f"vip-{self.name}").start()
        except Exception:  # noqa: BLE001 - 线程创建失败也要清标志
            with self._vip_lock:
                self._vip_refreshing = False

    def _vip_fetch_blocking(self) -> dict[str, Any]:
        """首次无缓存：短超时同步拉取，保证 UI 首帧也不会长时间卡住。"""
        try:
            result = self._fetch_vip_status()
        except Exception:  # noqa: BLE001
            result = {"label": "", "is_vip": False, "known": False}
        with self._vip_lock:
            self._vip_cache = result
            self._vip_cache_at = time.monotonic()
            self._vip_refreshing = False
        return dict(result)

    def prime_vip_status(self) -> None:
        """由桥接启动线程调用，预热会员状态缓存，UI 首帧即可命中。"""
        self.vip_status()

    def _fetch_vip_status(self) -> dict[str, Any]:
        """各平台实现真正的会员状态查询（可含外网请求）。"""
        return {"label": "", "is_vip": False, "known": False}

    def credential(self) -> dict[str, Any]:
        providers = self.settings.get("providers", {})
        value = providers.get(self.config_key, {})
        return value if isinstance(value, dict) else {}

    def enabled(self) -> bool:
        return bool(self.credential().get("enabled"))

    def hint(self) -> str:
        if not self.enabled():
            return self.hint_text
        return self._last_error

    def search(self, query: str) -> list[dict[str, Any]]:
        if not self.enabled():
            self._last_error = ""
            return []
        try:
            return self._search(query)
        except Exception as exc:  # noqa: BLE001 - 单平台失败不影响其他平台
            self._last_error = f"{self.name} 搜索失败: {type(exc).__name__}: {str(exc)[:120]}"
            return []

    def _search(self, query: str) -> list[dict[str, Any]]:
        raise NotImplementedError

    def resolve(self, track: dict[str, Any]) -> str:
        if not self.enabled():
            self._last_error = self.hint_text
            return ""
        try:
            return self._resolve(track)
        except Exception as exc:  # noqa: BLE001
            self._last_error = f"{self.name} 播放失败: {type(exc).__name__}: {str(exc)[:120]}"
            return ""

    def _resolve(self, track: dict[str, Any]) -> str:
        raise NotImplementedError

    def all(self) -> list[dict[str, Any]]:
        return []

    def lyrics(self, track: dict[str, Any]) -> str:
        """返回原始 LRC 文本；不支持的平台返回空串，由桥接降级为无歌词。"""
        return ""

    def lyrics_both(self, track: dict[str, Any]) -> tuple[str, str]:
        """返回 (原文 LRC, 中文翻译 LRC)；子类覆盖以一次请求同时取回两种歌词。"""
        return "", ""


class NeteaseProvider(OnlineProvider):
    name = "netease"
    config_key = "netease"
    hint_text = "未启用网易云：在 settings.json 把 providers.netease.enabled 设为 true（无需 cookie 可搜可播有权曲目）。"

    def _search(self, query: str) -> list[dict[str, Any]]:
        payload = self._post(
            "https://music.163.com/api/search/get/web",
            {"s": query, "type": "1", "offset": "0", "limit": "20", "csrf_token": ""},
            {"Referer": "https://music.163.com/"},
        )
        data = parse_json(payload).get("result", {}).get("songs", [])
        tracks: list[dict[str, Any]] = []
        for song in data:
            if not isinstance(song, dict):
                continue
            artists = song.get("artists") or song.get("ar") or []
            artist = artists[0].get("name", "") if artists and isinstance(artists[0], dict) else ""
            tracks.append(make_track(str(song.get("id", "")), str(song.get("name", "")), artist, self.name))
        return tracks

    def _fetch_vip_status(self) -> dict[str, Any]:
        result: dict[str, Any] = {"label": "网易云未登录", "is_vip": False, "known": False}
        if not self.enabled():
            return result
        cookie = self.credential().get("cookie", "")
        if not cookie:
            result["label"] = "网易云未登录（有权曲目可播）"
            return result
        try:
            payload = self._post(
                "https://music.163.com/api/w/nuser/account/get", {},
                {"Referer": "https://music.163.com/", "Cookie": cookie},
                timeout=self.VIP_FETCH_TIMEOUT_SEC,
            )
            profile = (parse_json(payload).get("profile") or {})
            if profile:
                vip_level = int(profile.get("vipLevel") or 0)
                is_vip = vip_level > 0
                result.update({
                    "label": f"网易云黑胶 VIP Lv{vip_level}" if is_vip else "网易云非会员",
                    "is_vip": is_vip, "known": True,
                })
        except Exception:  # noqa: BLE001
            result["label"] = "网易云会员状态未知"
        return result

    def _resolve(self, track: dict[str, Any]) -> str:
        cookie = self.credential().get("cookie", "")
        headers = {"Referer": "https://music.163.com/"}
        if cookie:
            headers["Cookie"] = cookie
        payload = self._post(
            "https://music.163.com/api/song/enhance/player/url/v1",
            {"ids": json.dumps([track["id"]]), "level": "standard", "encodeType": "mp3", "csrf_token": ""},
            headers,
        )
        data = parse_json(payload).get("data", [])
        url = data[0].get("url") if data and isinstance(data[0], dict) else ""
        if not url:
            self._last_error = "网易云未返回该曲目播放地址（版权/会员限制）"
            return ""
        return self.cache.fetch(self.name, track["id"], url, self._get)

    def lyrics(self, track: dict[str, Any]) -> str:
        return self.lyrics_both(track)[0]

    def lyrics_both(self, track: dict[str, Any]) -> tuple[str, str]:
        headers = {"Referer": "https://music.163.com/"}
        cookie = self.credential().get("cookie", "")
        if cookie:
            headers["Cookie"] = cookie
        payload = self._post(
            "https://music.163.com/api/song/lyric",
            {"id": str(track.get("id", "")), "lv": "1", "kv": "1", "tv": "1", "csrf_token": ""},
            headers,
        )
        data = parse_json(payload)
        original = str((data.get("lrc") or {}).get("lyric") or "")
        translated = str((data.get("tlyric") or {}).get("lyric") or "")
        return original, translated


def netease_translation_for(
    title: str,
    artist: str,
    get: Callable[..., bytes] = http_get,
    timeout: float = 4.0,
) -> str:
    """按标题+歌手从网易云公开歌词接口补中文译文。

    QQ 的歌词接口常有原文但 trans 字段为空（尤其日语歌），网易云的 tlyric 则通常有译文。
    只取公开搜索/歌词接口、无需登录；匹配不上就返回空，绝不张冠李戴。
    """
    if not title:
        return ""
    query = " ".join(part for part in (title.strip(), artist.strip()) if part)
    if not query:
        return ""

    def norm(value: Any) -> str:
        return re.sub(r"\s+", "", str(value or "")).casefold()

    try:
        search_url = "https://music.163.com/api/search/get?" + urllib.parse.urlencode(
            {"s": query, "type": 1, "offset": 0, "limit": 5})
        data = parse_json(get(search_url, {"Referer": "https://music.163.com/"}, timeout))
        songs = ((data.get("result") or {}).get("songs") or []) if isinstance(data, dict) else []
        wanted_title = norm(title)
        wanted_artist = norm(artist)
        match = None
        for song in songs:
            if not isinstance(song, dict) or norm(song.get("name")) != wanted_title:
                continue
            names = song.get("artists") or song.get("ar") or []
            joined = norm(" ".join(str(a.get("name", "")) for a in names if isinstance(a, dict)))
            if wanted_artist and joined and wanted_artist not in joined and joined not in wanted_artist:
                continue
            match = song
            break
        if not match:
            return ""
        lyric_url = "https://music.163.com/api/song/lyric?" + urllib.parse.urlencode(
            {"id": str(match.get("id", "")), "lv": "1", "kv": "1", "tv": "1", "csrf_token": ""})
        lyric_data = parse_json(get(lyric_url, {"Referer": "https://music.163.com/"}, timeout))
        if not isinstance(lyric_data, dict):
            return ""
        return str((lyric_data.get("tlyric") or {}).get("lyric") or "")
    except Exception:  # noqa: BLE001 - 跨源补齐失败只影响译文，原文照常显示
        return ""


class QQProvider(OnlineProvider):
    name = "qq"
    config_key = "qq"
    hint_text = "未启用 QQ 音乐；须先点「登录 QQ」取得 cookie，才能读取账号收藏。"
    PROFILE_URL = "https://c.y.qq.com/rsc/fcgi-bin/fcg_get_profile_homepage.fcg"
    PLAYLIST_URL = "https://c.y.qq.com/qzone/fcg-bin/fcg_ucc_getcdinfo_byids_cp.fcg"

    def __init__(self, *args, **kwargs) -> None:
        super().__init__(*args, **kwargs)
        # vkey 签名数小时内有效：短时缓存避免每次切歌都发一次外网请求（延迟/失败主因）。
        self._vkey_cache: dict[str, tuple[float, list[str]]] = {}

    def account_uin(self) -> str:
        cookie = self.credential().get("cookie", "")
        for pattern in (r"(?:^|;\s*)uin=o?(\d+)", r"(?:^|;\s*)qqmusic_uin=o?(\d+)"):
            found = re.search(pattern, cookie, re.IGNORECASE)
            if found:
                return found.group(1)
        return ""

    def _headers(self) -> dict[str, str]:
        headers = {"Referer": "https://y.qq.com/"}
        cookie = self.credential().get("cookie", "")
        if cookie:
            headers["Cookie"] = cookie
        return headers

    def _call(self, module: str, method: str, param: dict[str, Any],
              timeout: float | None = None) -> dict[str, Any]:
        uin = self.account_uin()
        body = {
            "req": {"module": module, "method": method, "param": param},
            "comm": {"uin": int(uin) if uin.isdigit() else 0, "format": "json", "ct": 24, "cv": 0},
        }
        url = "https://u.y.qq.com/cgi-bin/musicu.fcg?" + urllib.parse.urlencode(
            {"data": json.dumps(body, separators=(",", ":")), "format": "json"}
        )
        if timeout is None:
            return parse_json(self._get(url, self._headers()))
        return parse_json(self._get(url, self._headers(), timeout))

    def _fetch_vip_status(self) -> dict[str, Any]:
        """读取当前 QQ 账号会员状态；接口失败只返回未知，绝不假装是会员。"""
        result: dict[str, Any] = {"label": "QQ 未登录", "is_vip": False, "known": False}
        if not self.enabled() or not self.account_uin():
            return result
        try:
            data = self._call("VipLogin.VipLoginInter", "vip_login_base", {},
                              timeout=self.VIP_FETCH_TIMEOUT_SEC).get("req", {})
            if data.get("code") != 0:
                result["label"] = "QQ 会员状态未知"
                return result
            identity = (data.get("data") or {}).get("identity") or {}
            is_vip = bool(identity.get("vip"))
            if is_vip:
                huge = bool(identity.get("HugeVip"))
                result["label"] = f"QQ 豪华绿钻 Lv{identity.get('level', 1)}" if huge else f"QQ 绿钻 Lv{identity.get('level', 1)}"
            else:
                result["label"] = "QQ 非会员"
            result.update({"is_vip": is_vip, "known": True, "overdate": identity.get("overdate", "")})
        except Exception as exc:  # noqa: BLE001
            result["label"] = "QQ 会员状态未知"
        self.account_info["vip"] = result
        return result

    def _search(self, query: str) -> list[dict[str, Any]]:
        data = self._call(
            "music.search.SearchCgiService",
            "DoSearchForQQMusicDesktop",
            {"query": query, "page_num": 1, "num_per_page": 20, "search_type": 0},
        )
        songs = data.get("req", {}).get("data", {}).get("body", {}).get("song", {}).get("list", [])
        tracks = [self._song_to_track(song) for song in songs]
        tracks = [track for track in tracks if track]
        if not tracks:
            self._last_error = "QQ 音乐搜索返回空（可能需要登录 cookie，或该接口在你的网络下不可用）"
        return tracks

    @staticmethod
    def _song_to_track(song: Any) -> dict[str, Any] | None:
        """搜索用 mid/name/pay.pay_play，歌单用 songmid/songname/pay.payplay；两种都要兼容。"""
        if not isinstance(song, dict):
            return None
        mid = song.get("songmid") or song.get("mid") or ""
        title = song.get("songname") or song.get("name") or ""
        if not mid:
            return None
        singers = song.get("singer") or []
        artist = ", ".join(
            str(item.get("name", "")) for item in singers if isinstance(item, dict) and item.get("name")
        )
        pay = song.get("pay") if isinstance(song.get("pay"), dict) else {}
        # 会员曲目：pay_play / payplay = 1。带此标记时非会员拿不到直链。
        vip = bool(pay.get("pay_play", pay.get("payplay", 0)))
        action = song.get("action") if isinstance(song.get("action"), dict) else {}
        if action.get("msgpay"):
            vip = True
        return make_track(str(mid), str(title), artist, "qq", vip=vip)

    def profile(self) -> dict[str, Any]:
        """读取登录账号的主页信息：含「我喜欢」歌单 id 与自建歌单。"""
        uin = self.account_uin()
        if not uin:
            self._last_error = "QQ cookie 里没有 uin，请重新点「登录 QQ 音乐」"
            return {}
        query = {
            "cguid": "", "g_tk": "5381", "loginUin": uin, "hostUin": "0", "format": "json",
            "inCharset": "utf8", "outCharset": "utf-8", "notice": "0", "platform": "yqq",
            "needNewCode": "0", "cid": "205360838", "ct": "20", "userid": uin,
            "reqfrom": "1", "reqtype": "0",
        }
        data = parse_json(self._get(self.PROFILE_URL + "?" + urllib.parse.urlencode(query), self._headers()))
        if data.get("code") not in (0, None) or not isinstance(data.get("data"), dict):
            self._last_error = f"QQ 账号信息读取失败（code={data.get('code')}），cookie 可能已过期"
            return {}
        self.account_info["uin"] = uin
        self._last_error = ""
        return data["data"]

    def playlists(self) -> list[dict[str, Any]]:
        profile = self.profile()
        if not profile:
            return []
        result: list[dict[str, Any]] = []
        for item in profile.get("mymusic") or []:
            if isinstance(item, dict) and item.get("title") in ("我喜欢", "我喜欢的音乐") and item.get("id") not in ("", "0", None):
                result.append({"id": str(item["id"]), "name": "我喜欢", "count": item.get("subtitle", "")})
        created = profile.get("mydiss") or {}
        for item in created.get("list") or []:
            if isinstance(item, dict) and item.get("dissid"):
                result.append({"id": str(item["dissid"]), "name": str(item.get("title", "")), "count": item.get("subtitle", "")})
        self.account_info["playlists"] = result
        return result

    def favorite_playlist_id(self, profile: dict[str, Any] | None = None) -> str:
        data = profile if profile is not None else self.profile()
        for item in data.get("mymusic") or []:
            if isinstance(item, dict) and item.get("title") in ("我喜欢", "我喜欢的音乐") and item.get("id") not in ("", "0", None):
                return str(item["id"])
        return ""

    def _playlist_tracks(self, dissid: str, label: str, limit: int = 5000) -> list[dict[str, Any]]:
        if not dissid:
            self._last_error = "QQ 账号没有可用的「我喜欢」歌单"
            return []
        query = {
            "type": "1", "json": "1", "utf8": "1", "onlysong": "0", "disstid": dissid,
            "format": "json", "g_tk": "5381", "loginUin": self.account_uin() or "0",
            "hostUin": "0", "inCharset": "utf8", "outCharset": "utf-8", "notice": "0",
            "platform": "yqq", "needNewCode": "0",
        }
        data = parse_json(self._get(self.PLAYLIST_URL + "?" + urllib.parse.urlencode(query), self._headers()))
        if data.get("code") not in (0, None):
            self._last_error = f"QQ 歌单读取失败（code={data.get('code')}），cookie 可能已过期"
            return []
        cdlist = data.get("cdlist") or []
        entry = cdlist[0] if cdlist and isinstance(cdlist[0], dict) else {}
        songs = entry.get("songlist") or []
        total = int(entry.get("total_song_num") or len(songs))
        tracks = [track for song in songs[:limit] if (track := self._song_to_track(song))]
        self.account_info.update({"playlist": label, "playlist_id": dissid, "loaded": len(tracks), "total": total})
        if not tracks:
            self._last_error = f"QQ 歌单「{label}」里没有可读取的曲目"
        else:
            self._last_error = f"已读取 QQ 账号「{label}」{len(tracks)}/{total} 首"
        return tracks

    def user_favorites(self, limit: int = 5000) -> list[dict[str, Any]]:
        profile = self.profile()
        if not profile:
            return []
        return self._playlist_tracks(self.favorite_playlist_id(profile), "我喜欢", limit)

    def playlist_tracks(self, dissid: str, limit: int = 5000) -> list[dict[str, Any]]:
        return self._playlist_tracks(str(dissid), "账号歌单", limit)

    def all(self) -> list[dict[str, Any]]:
        # 选中 QQ 来源点「全部」时，直接给出账号收藏，而不是空列表。
        if not self.enabled():
            return []
        return self.user_favorites()

    def _vkey_candidates(self, mid: str) -> list[str]:
        """请求 vkey，返回所有可用直链（多个 CDN host × 多个 MP3 音质）。

        QQ 客户端能播但桥接下载失败的曲目，多数是首个 host 被区域/运营商限制，
        或单一音质文件名无 purl。这里一次请求多档文件名，再展开所有 sip host。
        """
        # vkey 签名短时间内可复用：切歌/切回同一首不再发外网请求，降低延迟与失败率。
        key = f"{self.account_uin() or '0'}:{mid}"
        cached = getattr(self, "_vkey_cache", {}).get(key)
        if cached and time.monotonic() - cached[0] < 1800.0:
            return cached[1]
        # M500 = 192kbps MP3，是游戏 FMOD 能解的音质；M4A(C400) 不作为候选项。
        filename = f"M500{mid}.mp3"
        data = self._call(
            "vkey.GetVkeyServer",
            "CgiGetVkey",
            {
                "guid": "9167391000",
                "songmid": [mid],
                "songtype": [0],
                "uin": self.account_uin() or "0",
                "loginflag": 1,
                "platform": "20",
                "filename": [filename],
            },
            timeout=8.0,  # vkey 在切歌同步路径上；8s 兼顾慢网络与不长时间卡住
        )
        reply = data.get("req") or data.get("req_0") or {}
        req = reply.get("data") or {}
        # 关键：vkey 通常返回多个 sip（CDN host），客户端会逐个尝试；
        # 桥接以前只用 hosts[0]，该 host 被区域/运营商限制时下载失败，但 QQ 本体能播。
        hosts = [h for h in (req.get("sip") or []) if isinstance(h, str) and h]
        if not hosts:
            hosts = ["https://dl.stream.qqmusic.qq.com"]
        paths = [info["purl"] for info in (req.get("midurlinfo") or [])
                 if isinstance(info, dict) and info.get("purl")]
        urls: list[str] = []
        for path in paths:
            for host in hosts:
                urls.append(f"{host}{'' if host.endswith('/') else '/'}{path}")
        if urls:
            getattr(self, "_vkey_cache", {})[key] = (time.monotonic(), urls)
        return urls

    def _vkey_url(self, mid: str, filename: str) -> str:
        """兼容旧调用：返回指定文件名的首个直链。"""
        candidates = self._vkey_candidates(mid)
        return candidates[0] if candidates else ""

    def _resolve(self, track: dict[str, Any]) -> str:
        mid = str(track["id"])
        # 游戏 FMOD 不支持 M4A/AAC（createStream 返回 19），只取 MP3 音质。
        urls = self._vkey_candidates(mid)
        if not urls:
            if track.get("vip"):
                self._last_error = "该曲目需要 QQ 音乐会员，当前账号非会员，已跳过"
            else:
                self._last_error = "QQ 音乐未返回 MP3 播放地址（版权限制或需登录）"
            return ""

        # 备用下载：把多个 CDN host 交给 cache.fetch 并行竞速，首个可用即返回。
        # 关键：绝不能在 get 回调里再展开一次所有 host——那样每个 cache 通道都会
        # 重跑全部 host，attempt 数变成 host×通道的乘积，单个 resolve 可能阻塞数分钟；
        # 连点「下一首」会让多个下载线程堆积，桥接无响应，进而拖住游戏 UI。
        # cache.fetch 已保留 purl 的签名查询，直接用即可。
        primary = urls[0]
        # 超时过长会卡切歌、过短在慢网络下频繁 HTTP 失败；预取在后台先下载，
        # 用户点歌时通常已命中缓存，这里的 12s 只是兜底。
        return self.cache.fetch(self.name, mid, primary, self._get, urls=urls, timeout=12.0)

    @staticmethod
    def _replace_host(url: str, candidate: str) -> str:
        """取 candidate 的 scheme+host，拼上 url 的路径与查询（purl 签名必须保留）。"""
        base = urllib.parse.urlsplit(candidate)
        current = urllib.parse.urlsplit(url)
        return urllib.parse.urlunsplit((
            base.scheme or current.scheme,
            base.netloc or current.netloc,
            current.path,
            current.query,
            "",
        ))

    def lyrics(self, track: dict[str, Any]) -> str:
        return self.lyrics_both(track)[0]

    def lyrics_both(self, track: dict[str, Any]) -> tuple[str, str]:
        mid = str(track.get("id", ""))
        if not mid:
            return "", ""
        query = urllib.parse.urlencode({
            "songmid": mid, "format": "json", "nobase64": "1", "g_tk": "5381",
            "loginUin": self.account_uin() or "0", "hostUin": "0", "platform": "yqq",
            "needNewCode": "0",
        })
        data = parse_json(self._get(
            "https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg?" + query,
            self._headers(),
        ))

        def decode(raw: Any) -> str:
            text = raw if isinstance(raw, str) else ""
            if not text:
                return ""
            # 某些地区/网关会忽略 nobase64；碰到 base64 就解码一次。
            if "[" not in text and re.fullmatch(r"[A-Za-z0-9+/=\s]+", text):
                try:
                    import base64
                    return base64.b64decode(text).decode("utf-8", "replace")
                except Exception:  # noqa: BLE001
                    return ""
            return text

        return decode(data.get("lyric")), decode(data.get("trans"))


class SpotifyProvider(OnlineProvider):
    name = "spotify"
    config_key = "spotify"
    hint_text = "未启用 Spotify：需 client_id/client_secret；Web API 仅提供 30 秒试听预览。"

    def _fetch_vip_status(self) -> dict[str, Any]:
        return {"label": "Spotify 试听（无需会员）", "is_vip": False, "known": True}

    def _access_token(self) -> str:
        if self._token:
            return self._token
        cred = self.credential()
        client_id, secret = cred.get("client_id", ""), cred.get("client_secret", "")
        if not client_id or not secret:
            raise RuntimeError("缺少 client_id/client_secret")
        import base64

        basic = base64.b64encode(f"{client_id}:{secret}".encode()).decode()
        payload = self._post(
            "https://accounts.spotify.com/api/token",
            {"grant_type": "client_credentials"},
            {"Authorization": f"Basic {basic}"},
        )
        self._token = parse_json(payload).get("access_token", "")
        if not self._token:
            raise RuntimeError("获取 access_token 失败")
        return self._token

    def _search(self, query: str) -> list[dict[str, Any]]:
        token = self._access_token()
        url = "https://api.spotify.com/v1/search?" + urllib.parse.urlencode(
            {"q": query, "type": "track", "limit": 20}
        )
        items = parse_json(self._get(url, {"Authorization": f"Bearer {token}"})).get("tracks", {}).get("items", [])
        tracks: list[dict[str, Any]] = []
        for item in items:
            if not isinstance(item, dict):
                continue
            artists = item.get("artists") or []
            artist = artists[0].get("name", "") if artists and isinstance(artists[0], dict) else ""
            tracks.append(
                make_track(
                    str(item.get("id", "")),
                    str(item.get("name", "")),
                    artist,
                    self.name,
                    preview_url=item.get("preview_url") or "",
                )
            )
        if not tracks:
            self._last_error = "Spotify 搜索无结果"
        return tracks

    def _resolve(self, track: dict[str, Any]) -> str:
        url = track.get("preview_url", "")
        if not url:
            self._last_error = "Spotify 未提供预览（完整播放需官方 SDK 与商业授权）"
            return ""
        return self.cache.fetch(self.name, track["id"], url, self._get)


class AppleProvider(OnlineProvider):
    name = "apple"
    config_key = "apple"
    hint_text = "未启用 Apple Music：iTunes Search API 仅提供 30 秒试听预览。"

    def _fetch_vip_status(self) -> dict[str, Any]:
        return {"label": "Apple 试听（无需会员）", "is_vip": False, "known": True}

    def _search(self, query: str) -> list[dict[str, Any]]:
        country = self.credential().get("country", "us")
        url = "https://itunes.apple.com/search?" + urllib.parse.urlencode(
            {"term": query, "entity": "song", "limit": 20, "country": country}
        )
        results = parse_json(self._get(url)).get("results", [])
        tracks: list[dict[str, Any]] = []
        for item in results:
            if not isinstance(item, dict):
                continue
            tracks.append(
                make_track(
                    str(item.get("trackId", "")),
                    str(item.get("trackName", "")),
                    str(item.get("artistName", "")),
                    self.name,
                    preview_url=item.get("previewUrl") or "",
                )
            )
        if not tracks:
            self._last_error = "Apple Music 搜索无结果"
        return tracks

    def _resolve(self, track: dict[str, Any]) -> str:
        url = track.get("preview_url", "")
        if not url:
            self._last_error = "Apple Music 未提供预览（完整播放需 Apple Music 授权）"
            return ""
        return self.cache.fetch(self.name, track["id"], url, self._get)
