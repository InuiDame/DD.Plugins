#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""MusicPlayer 本地桥接服务（Python 标准库，无需 pip 依赖）。

两个监听端口：
  17321  TCP，一行一个 JSON，与游戏内 MusicPlayer.dll 交换状态与热键命令。
  17322  HTTP，配套窗口（浏览器页面）：搜索 / 收藏 / 播放控制 / 凭据配置。

打开配套窗口：浏览器访问 http://127.0.0.1:17322/

在线平台（见 providers.py）：
  local    完整可用，扫描本地目录。
  netease  搜索 + 有权曲目直链（无需 cookie 也能搜；cookie 用于会员曲目）。
  qq       搜索 + vkey 链路，接口变动频繁，需本机 cookie 验证。
  spotify  Client Credentials 搜索 + 30 秒官方试听预览。
  apple    iTunes Search API + 30 秒官方试听预览。

所有平台只使用公开/账号有权访问的内容，不绕过 DRM；凭据只留在桥接进程。
"""

from __future__ import annotations

import hashlib
import json
import os
import random
import re
import shutil
import socketserver
import sys
import threading
import time
import urllib.parse
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

import contextlib

# 单测常用 object.__new__ 构造对象，可能没有锁字段；空锁用于这类兜底路径。
_NULL_LOCK = contextlib.nullcontext()

# 嵌入式 Python 的 ._pth 不会把脚本目录加入 sys.path，这里显式补上。
_SCRIPT_DIR_FOR_IMPORT = str(Path(__file__).resolve().parent)
if _SCRIPT_DIR_FOR_IMPORT not in sys.path:
    sys.path.insert(0, _SCRIPT_DIR_FOR_IMPORT)

from cookie_helper import LoginManager
from spotify_auth import DEFAULT_REDIRECT, SpotifyAuth
from providers import (
    AppleProvider,
    Cache,
    NeteaseProvider,
    QQProvider,
    SpotifyProvider,
    netease_translation_for,
)

HOST = "127.0.0.1"
IPC_PORT = 17321
UI_PORT = 17322
IDLE_EXIT_SEC = 90  # 游戏退出 / 没有插件连接且无人操作后自动结束，像普通 mod 一样随游戏生灭
AUDIO_EXT = {".mp3", ".flac", ".wav", ".m4a", ".ogg", ".aac"}
HERE = Path(__file__).resolve().parent
# 玩家数据放在 %APPDATA%，不随工坊更新被清掉，也不要求游戏安装目录可写。
_appdata = os.environ.get("APPDATA")
DATA_DIR = (Path(_appdata) / "DDMusicPlayer") if _appdata else (Path.home() / ".ddmusicplayer")
try:
    DATA_DIR.mkdir(parents=True, exist_ok=True)
except OSError:
    DATA_DIR = HERE  # 极端情况兜底：功能可用，但工坊更新可能清掉数据

SETTINGS_PATH = DATA_DIR / "settings.json"
FAVORITES_PATH = DATA_DIR / "favorites.json"
CACHE_PATH = DATA_DIR / "cache"


def _migrate_legacy_data() -> None:
    """一次性把旧版放在 mod/bridge/ 下的数据搬到 %APPDATA%，不覆盖新位置已有数据。"""
    if DATA_DIR == HERE:
        return
    try:
        for name in ("settings.json", "favorites.json"):
            old = HERE / name
            new = DATA_DIR / name
            if old.is_file() and not new.exists():
                shutil.copy2(old, new)
        for name in ("cache", "browser-profile"):
            old = HERE / name
            new = DATA_DIR / name
            if old.is_dir() and not new.exists():
                shutil.copytree(old, new)
    except OSError as exc:
        print(f"[bridge] legacy data migration skipped: {exc}", flush=True)


_migrate_legacy_data()
LOGIN = LoginManager(SETTINGS_PATH, DATA_DIR / "browser-profile")
STARTED_AT = time.monotonic()
LAST_ACTIVITY = STARTED_AT


def log(message: str) -> None:
    print(f"[bridge] {message}", flush=True)


SPOTIFY = SpotifyAuth(SETTINGS_PATH, log)


def touch() -> None:
    global LAST_ACTIVITY
    LAST_ACTIVITY = time.monotonic()


def spotify_api(method: str, path: str, body: dict[str, Any] | None = None) -> bool:
    """调用 Spotify Web API 的本地薄封装；失败只记日志，不抛到 HTTP 线程。"""
    token = SPOTIFY.access_token()
    if not token:
        log("Spotify API called without access token")
        return False
    url = "https://api.spotify.com/v1" + path
    data = json.dumps(body).encode("utf-8") if body is not None else None
    request = urllib.request.Request(
        url, data=data, method=method,
        headers={"Authorization": f"Bearer {token}", "Content-Type": "application/json"},
    )
    try:
        with urllib.request.urlopen(request, timeout=10) as response:
            return 200 <= response.status < 300
    except Exception as exc:  # noqa: BLE001
        log(f"Spotify API failed: {type(exc).__name__}: {exc}")
        return False


def load_json(path: Path, default: Any) -> Any:
    try:
        if path.exists():
            return json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        log(f"cannot read {path.name}: {exc}")
    return default


def save_json(path: Path, value: Any) -> None:
    try:
        path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")
    except Exception as exc:
        log(f"cannot write {path.name}: {exc}")


ERROR_HINT_TTL_SEC = 8.0  # 播放错误只在播放器面板显示，8 秒后自动消失（不再占用歌词字幕层）


def parse_lrc(text: str) -> list[tuple[int, str]]:
    """把 LRC 文本解析成 [(毫秒, 歌词行)]，按时间升序；空行/元数据跳过。"""
    import re

    stamp = re.compile(r"\[(\d{1,3}):(\d{1,2})(?:[.:](\d{1,3}))?\]")
    result: list[tuple[int, str]] = []
    for line in text.splitlines():
        matches = list(stamp.finditer(line))
        if not matches:
            continue
        content = stamp.sub("", line).strip()
        if not content:
            continue
        for match in matches:
            minutes = int(match.group(1))
            seconds = int(match.group(2))
            fraction = match.group(3) or "0"
            if len(fraction) == 1:
                fraction += "00"
            elif len(fraction) == 2:
                fraction += "0"
            millis = ((minutes * 60) + seconds) * 1000 + int(fraction[:3])
            result.append((millis, content))
    result.sort(key=lambda item: item[0])
    return result


def lyric_at(lines: list[tuple[int, str]], pos_ms: int) -> str:
    """取当前时间对应的歌词行；返回空串表示前奏/间奏。"""
    found = ""
    for stamp, text in lines:
        if stamp > pos_ms:
            break
        found = text
    return found


def lyric_progress_at(lines: list[tuple[int, str]], pos_ms: int) -> float:
    """当前歌词行内的进度 0..1（歌词定位用）；前奏返回 0。"""
    if not lines:
        return 0.0
    current = -1
    for i, (stamp, _) in enumerate(lines):
        if stamp > pos_ms:
            break
        current = i
    if current < 0:
        return 0.0
    start = lines[current][0]
    end = lines[current + 1][0] if current + 1 < len(lines) else start + 5000
    if end <= start:
        return 0.0
    return max(0.0, min(1.0, (pos_ms - start) / float(end - start)))


class Track(dict):
    @staticmethod
    def make(track_id: str, title: str, artist: str, source: str, path: str = "") -> "Track":
        return Track(id=track_id, title=title, artist=artist, source=source, path=path)

    @property
    def label(self) -> str:
        return f"{self.get('title', '?')} — {self.get('artist', '?')}"


class LocalProvider:
    name = "local"

    def __init__(self, settings: dict[str, Any], favorites: set[str], cache: Cache) -> None:
        self.settings = settings
        self.favorites = favorites
        self.cache = cache

    def hint(self) -> str:
        root = self._library()
        return "" if root.is_dir() else f"本地曲库目录不存在: {root}"

    def vip_status(self) -> dict[str, Any]:
        return {"label": "本地曲库（无需会员）", "is_vip": False, "known": True}

    def _library(self) -> Path:
        raw = self.settings.get("library_path") or str(Path.home() / "Music")
        return Path(raw).expanduser()

    def _scan(self) -> list[Track]:
        root = self._library()
        if not root.is_dir():
            return []
        result: list[Track] = []
        try:
            for file in root.rglob("*"):
                if file.suffix.lower() not in AUDIO_EXT:
                    continue
                stem = file.stem
                if " - " in stem:
                    artist, title = stem.split(" - ", 1)
                else:
                    artist, title = "未知艺人", stem
                key = hashlib.sha1(str(file).encode("utf-8")).hexdigest()[:16]
                result.append(Track.make(key, title.strip(), artist.strip(), self.name, str(file)))
        except Exception as exc:
            log(f"library scan failed: {exc}")
        return sorted(result, key=lambda t: t["title"].lower())

    def search(self, query: str) -> list[Track]:
        needle = query.strip().lower()
        tracks = self._scan()
        if not needle:
            return tracks
        return [t for t in tracks if needle in t["title"].lower() or needle in t["artist"].lower()]

    def all(self) -> list[Track]:
        return self._scan()

    def resolve(self, track: Track) -> str:
        return track.get("path", "")


class MusicApp:
    def __init__(self) -> None:
        self.settings = load_json(SETTINGS_PATH, {
            "library_path": str(Path.home() / "Music"),
            "providers": {},
        })
        raw_favorites = load_json(FAVORITES_PATH, [])
        self.favorites: set[str] = set()
        self.favorite_tracks: dict[str, Track] = {}
        for entry in raw_favorites:
            if isinstance(entry, dict) and entry.get("id"):
                self.favorite_tracks[str(entry["id"])] = Track(entry)
            elif isinstance(entry, str):
                self.favorites.add(entry)
        cache = Cache(CACHE_PATH)
        self.providers: dict[str, Any] = {LocalProvider.name: LocalProvider(self.settings, self.favorites, cache)}
        for provider in (NeteaseProvider, QQProvider, SpotifyProvider, AppleProvider):
            self.providers[provider.name] = provider(self.settings, self.favorites, cache)

        self.current_source = "local"
        self.tracks: list[Track] = []
        self.account_favorite_ids: set[str] = set()
        self.current: Track | None = None
        self.playing = False
        # 默认音量 50%；用户调音后写回 settings.json，下次启动沿用。
        ui = self.settings.get("ui") or {}
        try:
            self.volume = max(0.0, min(1.0, float(ui.get("default_volume", 0.5))))
        except (TypeError, ValueError):
            self.volume = 0.5
        mode = ui.get("play_mode", "sequence")
        self.ui_settings: dict[str, Any] = {
            "mute_game_music": bool(ui.get("mute_game_music", True)),
            "lyric_subtitle": bool(ui.get("lyric_subtitle", True)),
            "lyric_position": "bottom" if ui.get("lyric_position") == "bottom" else "top",
            "show_panel_on_start": bool(ui.get("show_panel_on_start", True)),
            "auto_start_bridge": bool(ui.get("auto_start_bridge", True)),
            "play_mode": mode if mode in ("sequence", "shuffle", "loop") else "sequence",
            "lyric_translation": bool(ui.get("lyric_translation", False)),
            "lyric_color": str(ui.get("lyric_color", "F0E8D6")),
        }
        self.last_hint = ""
        self.hint_until = 0.0  # monotonic 截止时间；0 表示常驻提示
        self.error_until = 0.0  # 只有播放错误才进字幕层
        self.lyrics: list[tuple[int, str]] = []
        self.lyrics_translated: list[tuple[int, str]] = []
        self.lyric_line = ""
        self.lyric_progress = 0.0
        self.pos_ms = 0
        # 本地播放时钟：部分环境下 FMOD_Channel_GetPosition 恒为 0，歌词不能依赖它。
        # 从收到 play 状态起按单调时钟推进，C++ 上报的位置仅作校准（取较大值）。
        self._clockStart = 0.0
        self._clockBasePos = 0
        self._clockRunning = False
        self._posLock = threading.Lock()
        self._pushLock = threading.Lock()
        self.play_mode = self.ui_settings["play_mode"]

        self._conn_lock = threading.Lock()
        self._conn: socket.socket | None = None
        self._state_lock = threading.Lock()
        self._applied_logins: set[str] = set()
        self.spotify_device = ""
        self.spotify_control: dict[str, str] = {}
        self.spotify_external = False

    def reload_settings(self) -> None:
        """凭据/设置由登录助手或设置面板写入后立刻生效，不必重启桥接。"""
        self.settings = load_json(SETTINGS_PATH, self.settings)
        cache = Cache(CACHE_PATH)
        for provider in self.providers.values():
            provider.settings = self.settings
            provider.cache = cache
        ui = self.settings.get("ui") or {}
        current = getattr(self, "ui_settings", {})
        for key, default in (("mute_game_music", True), ("lyric_subtitle", True),
                             ("show_panel_on_start", True), ("auto_start_bridge", True),
                             ("lyric_translation", False)):
            current[key] = bool(ui.get(key, default))
        current["lyric_position"] = "bottom" if ui.get("lyric_position") == "bottom" else "top"
        mode = ui.get("play_mode", "sequence")
        current["play_mode"] = mode if mode in ("sequence", "shuffle", "loop") else "sequence"
        current["lyric_color"] = str(ui.get("lyric_color", "F0E8D6"))
        self.ui_settings = current
        self.play_mode = current["play_mode"]
        # 翻译开关切换都要重新加载歌词：开启时补拉译文，关闭时回到纯原文。
        # load_lyrics 会保留 pos_ms，不会打断进度。
        if getattr(self, "current", None):
            self.load_lyrics(self.current)
        self.update_lyric()  # 翻译开关保存后立即生效

    # ---------- 提示与歌词 ----------
    def set_hint(self, text: str, ttl: float = 0.0, panel_only: bool = False) -> None:
        """提示默认只在播放器显示；播放错误传 panel_only=False + ttl>0 才进字幕层。"""
        self.last_hint = text or ""
        self.hint_until = time.monotonic() + ttl if self.last_hint and ttl > 0 else 0.0
        # panel_only 的提示（如「设置已保存」）即使带 ttl 也不进入字幕层。
        self.error_until = 0.0 if panel_only or not self.last_hint else self.hint_until

    def current_hint(self) -> str:
        """面板信息提示（常驻，例如「已读取 QQ 账号…」），不进字幕层。"""
        hint = getattr(self, "last_hint", "")
        until = getattr(self, "hint_until", 0.0)
        if until and time.monotonic() >= until:
            self.last_hint = ""
            self.hint_until = 0.0
            return ""
        return hint

    def current_error(self) -> str:
        """仅播放错误进字幕层；常驻信息与 panel_only 提示不能盖住歌词。"""
        until = getattr(self, "error_until", 0.0)
        if not until:
            return ""
        if time.monotonic() >= until:
            self.last_hint = ""
            self.hint_until = 0.0
            self.error_until = 0.0
            return ""
        return getattr(self, "last_hint", "")

    @staticmethod
    def _lyrics_paths(source: str, track: Track):
        lyric_dir = CACHE_PATH / "lyrics"
        safe_id = "".join(ch for ch in f"{source}-{track.get('id', '')}" if ch.isalnum() or ch in "-_")
        return lyric_dir, lyric_dir / f"{safe_id}.lrc", lyric_dir / f"{safe_id}.trans.lrc"

    def _fetch_lyrics_text(self, track, provider, source, raw, translated, want_translation,
                           cache_file, trans_file):
        """补齐原文/译文并落缓存，返回 (raw, translated)。"""
        try:
            if hasattr(provider, "lyrics_both") and (not raw or source == "netease"):
                fetched_raw, fetched_trans = provider.lyrics_both(track)
                if not raw:
                    raw = fetched_raw
                translated = fetched_trans or translated
            elif not raw and hasattr(provider, "lyrics"):
                raw = provider.lyrics(track)
            # QQ 歌词接口常有原文但 trans 为空（尤其外语歌）：按标题/歌手跨源补中文译文。
            if want_translation and not translated:
                translated = netease_translation_for(
                    str(track.get("title", "")), str(track.get("artist", "")), timeout=4.0)
        except Exception as exc:  # noqa: BLE001
            log(f"lyrics unavailable for {track.get('title', '')}: {type(exc).__name__}: {exc}")
            if not raw:
                raw, translated = "", ""
        if raw or translated:
            try:
                cache_file.parent.mkdir(parents=True, exist_ok=True)
                if raw:
                    cache_file.write_text(raw, encoding="utf-8")
                if translated:
                    trans_file.write_text(translated, encoding="utf-8")
            except OSError:
                pass
        return raw, translated

    def _lyrics_background(self, track, provider, source, raw, translated, want_translation,
                           cache_file, trans_file):
        raw, translated = self._fetch_lyrics_text(
            track, provider, source, raw, translated, want_translation, cache_file, trans_file)
        current = getattr(self, "current", None)
        if not current or current.get("id") != track.get("id") or current.get("source") != source:
            return  # 已经切到别的歌，丢弃过期结果
        self.lyrics = parse_lrc(raw)
        self.lyrics_translated = parse_lrc(translated)
        self.update_lyric()

    def load_lyrics(self, track: Track | None, background: bool = False) -> None:
        # 单测会用 object.__new__ 构造对象，属性用 getattr 兜底。
        # 注意：不重置 pos_ms——切歌/补拉译文时保留播放位置，歌词才能立即对上当前进度。
        self.lyrics = []
        self.lyrics_translated = []
        self.lyric_line = ""
        self.lyric_progress = 0.0
        if not track:
            return
        source = track.get("source", "")
        provider = self.providers.get(source)
        if not provider:
            return
        lyric_dir, cache_file, trans_file = self._lyrics_paths(source, track)
        raw = ""
        translated = ""
        for path, target in ((cache_file, "raw"), (trans_file, "trans")):
            if path.is_file():
                try:
                    value = path.read_text(encoding="utf-8")
                except OSError:
                    value = ""
                if target == "raw":
                    raw = value
                else:
                    translated = value
        want_translation = bool((getattr(self, "ui_settings", {}) or {}).get("lyric_translation"))
        have_both = bool(raw) and (bool(translated) or not want_translation)
        if background and not have_both:
            # 先用缓存里的原文立即显示；补拉交给后台线程，切歌不再等外网请求。
            self.lyrics = parse_lrc(raw)
            self.lyrics_translated = parse_lrc(translated)
            self.update_lyric()
            threading.Thread(
                target=self._lyrics_background,
                args=(track, provider, source, raw, translated, want_translation, cache_file, trans_file),
                name="lyrics-fetch", daemon=True,
            ).start()
            return
        if not have_both:
            raw, translated = self._fetch_lyrics_text(
                track, provider, source, raw, translated, want_translation, cache_file, trans_file)
        self.lyrics = parse_lrc(raw)
        self.lyrics_translated = parse_lrc(translated)
        self.update_lyric()

    # ---------- 本地播放时钟 ----------
    def clock_position_ms(self) -> int:
        """按单调时钟推算播放位置；FMOD 位置不可用时用它推进歌词。"""
        if not getattr(self, "_clockRunning", False) or getattr(self, "_clockStart", 0) <= 0:
            return 0
        with self._clock_lock():
            if not self._clockRunning or self._clockStart <= 0:
                return 0
            elapsed = int((time.monotonic() - self._clockStart) * 1000)
            return max(0, self._clockBasePos + elapsed)

    def _clock_lock(self):
        return getattr(self, "_posLock", None) or _NULL_LOCK

    def start_clock(self, base_ms: int = 0) -> None:
        with self._clock_lock():
            self._clockStart = time.monotonic()
            self._clockBasePos = max(0, int(base_ms))
            self._clockRunning = True

    def pause_clock(self) -> None:
        with self._clock_lock():
            if getattr(self, "_clockRunning", False) and getattr(self, "_clockStart", 0) > 0:
                self._clockBasePos += int((time.monotonic() - self._clockStart) * 1000)
                self._clockRunning = False

    def resume_clock(self) -> None:
        with self._clock_lock():
            if not getattr(self, "_clockRunning", False):
                self._clockStart = time.monotonic()

    def stop_clock(self) -> None:
        with self._clock_lock():
            self._clockRunning = False
            self._clockStart = 0.0
            self._clockBasePos = 0

    def update_lyric(self) -> None:
        lines = getattr(self, "lyrics", [])
        # FMOD 上报位置与本地时钟取较大者：上报可靠时精确同步，恒 0 时仍能推进。
        pos = getattr(self, "pos_ms", 0)
        clock_pos = self.clock_position_ms()
        if clock_pos > pos:
            pos = clock_pos
            self.pos_ms = pos
        line = lyric_at(lines, pos)
        ui = getattr(self, "ui_settings", {}) or {}
        translated = getattr(self, "lyrics_translated", [])
        if ui.get("lyric_translation") and translated:
            translation = lyric_at(translated, pos)
            if translation and translation != line:
                line = (line + "\n" + translation) if line else translation
        # 只在歌词行真正变化时推送，避免高频状态通知拖慢 UI。
        if line != getattr(self, "lyric_line", ""):
            self.lyric_line = line
            self.lyric_progress = lyric_progress_at(lines, pos)
            self.push_status()

    # ---------- 与游戏插件通信 ----------
    def register(self, connection: socket.socket) -> None:
        with self._conn_lock:
            old = self._conn
            self._conn = connection
        if old and old is not connection:
            try:
                old.close()
            except OSError:
                pass
        log("plugin connected")
        self.push_status()

    def unregister(self, connection: socket.socket) -> None:
        with self._conn_lock:
            if self._conn is connection:
                self._conn = None
        log("plugin disconnected")

    def push_status(self) -> None:
        track = self.current
        message = {
            "t": "status",
            "state": "playing" if self.playing else ("paused" if track else "stopped"),
            "title": track.get("title", "") if track else "",
            "artist": track.get("artist", "") if track else "",
            "source": track.get("source", "") if track else "",
            "id": track.get("id", "") if track else "",
            "path": track.get("path", "") if track else "",
            "pos_ms": getattr(self, "pos_ms", 0),
            "duration_ms": 0,
            "volume": self.volume,
            "hint": self.current_hint(),
            "error": self.current_error(),
            "lyric": getattr(self, "lyric_line", ""),
            "lyric_progress": getattr(self, "lyric_progress", 0.0),
            "play_mode": getattr(self, "play_mode", "sequence"),
            "settings": dict(getattr(self, "ui_settings", {})),
        }
        line = (json.dumps(message, ensure_ascii=False) + "\n").encode("utf-8")
        with self._conn_lock:
            connection = self._conn
        if not connection:
            return
        try:
            connection.sendall(line)
        except OSError as exc:
            log(f"push status failed: {exc}")

    def on_plugin_message(self, message: dict[str, Any]) -> None:
        command = message.get("cmd")
        if command in ("hello", None):
            self.push_status()
        elif command in ("toggle", "pause"):
            if self.spotify_external:
                self.spotify_control = {"action": "toggle"}
            else:
                self.toggle()
        elif command == "next":
            if self.spotify_external:
                self.spotify_control = {"action": "next"}
            else:
                self.next_track()
        elif command == "prev":
            if self.spotify_external:
                self.spotify_control = {"action": "prev"}
            else:
                self.prev_track()
        elif command == "stop":
            if self.spotify_external:
                self.spotify_control = {"action": "stop"}
            else:
                self.stop()
        elif command == "volume":
            # 游戏侧热键传相对增量（如 "0.05" / "-0.05"）。
            try:
                delta = float(message.get("arg", "0"))
            except (TypeError, ValueError):
                delta = 0.0
            self.set_volume(self.volume + delta)
            self.push_status()
        elif command == "mode":
            self.set_play_mode(message.get("arg", "cycle"))
        elif command == "pos":
            # FMOD 上报位置仅作校准：只有当它比本地时钟更靠前时才采用，
            # 避免 FMOD 位置恒 0 时把歌词进度反复拉回开头。
            try:
                reported = max(0, int(float(message.get("arg", "0"))))
            except (TypeError, ValueError):
                reported = 0
            if reported > getattr(self, "pos_ms", 0):
                self.pos_ms = reported
            self.update_lyric()

    # ---------- 播放控制 ----------
    def _is_vip_locked(self, track: Track) -> bool:
        """曲目需要会员且当前音源账号非会员 → 本源不可播。"""
        if not track.get("vip"):
            return False
        provider = self.providers.get(track.get("source", ""))
        return bool(provider and not provider.vip_status().get("is_vip"))

    def _can_play_via_fallback(self, track: Track) -> bool:
        """QQ 会员曲能否借网易云播放。

        这是内部兜底，不是用户主动选择音源，因此**不受 providers.netease.enabled 限制**：
        网易云搜索/播放的公开接口无需 cookie，实测可用。用户没开启网易云只是不把它
        列进搜索来源，不代表不能用来救 QQ 播不了的歌。
        """
        if track.get("source") != "qq":
            return False
        provider = self.providers.get("netease")
        return bool(provider and (hasattr(provider, "search") or hasattr(provider, "_search")))

    def _is_unplayable(self, track: Track) -> bool:
        """完全不可播：会员锁定且没有可用的跨源回退。"""
        if not self._is_vip_locked(track):
            return False
        return not self._can_play_via_fallback(track)

    def _new_seek(self) -> int:
        """用户主动切歌：递增代号，作废之前仍在后台下载/顺延的旧流程。"""
        with self._state_lock:
            self._seek_epoch = getattr(self, "_seek_epoch", 0) + 1
            return self._seek_epoch

    def _seek_stale(self, epoch: int) -> bool:
        """旧流程被新的手动切歌取代时返回 True，调用方必须立即停止、不得改状态。"""
        return epoch != getattr(self, "_seek_epoch", 0)

    def play_track(self, track: Track, explicit: bool = False,
                   _skip: set[str] | None = None,
                   _epoch: int | None = None) -> None:
        # 用户主动切歌会分配新代号；顺延/跨源重试沿用同一代号。
        # 每次可能阻塞的 resolve 前后都校验代号：期间用户点了别的歌就立刻停手，
        # 否则旧顺延恢复后会覆盖用户刚切到的能播曲目。
        epoch = self._new_seek() if _epoch is None else _epoch
        skip = _skip if _skip is not None else set()
        last_reason = ""
        while True:
            if self._seek_stale(epoch):
                return
            if self._is_vip_locked(track):
                # QQ 会员曲：先按歌名+歌手去网易云找同一首有权版本顶上。
                fallback_path, fallback_loose = "", False
                if self._can_play_via_fallback(track):
                    if self._seek_stale(epoch):
                        return
                    fallback_path, fallback_loose = self._resolve_from_netease(track)
                if self._seek_stale(epoch):
                    return
                if fallback_path:
                    track["path"] = fallback_path
                    with self._state_lock:
                        if self._seek_stale(epoch):
                            return
                        self.current = track
                        self.playing = True
                    self.pos_ms = 0
                    self.start_clock(0)
                    self.load_lyrics(track, background=True)
                    version = "网易云相似版本（可能非原唱）" if fallback_loose else "网易云版本"
                    self.set_hint(f"「{track.get('title', '')}」QQ 需会员，已改用{version}播放",
                                  ERROR_HINT_TTL_SEC)
                    self.push_status()
                    self._prefetch_next()
                    return
                source = track.get("source", "")
                status = self.providers[source].vip_status() if source in self.providers else {}
                last_reason = f"「{track.get('title', '')}」需要会员"
                self.set_hint(f"{last_reason}"
                              f"（{status.get('label', '')}），已跳过并继续播放", ERROR_HINT_TTL_SEC)
                log(self.current_hint())
                self.push_status()
            else:
                # Spotify 有 Premium token + SDK 设备时走官方浏览器播放器，音流不落地；
                # 游戏侧只负责静音 BGM，path 留空表示不调用本地 FMOD。
                if track.get("source") == "spotify" and self.spotify_device and SPOTIFY.access_token():
                    if self._seek_stale(epoch):
                        return
                    uri = f"spotify:track:{track.get('id', '')}"
                    self.spotify_control = {"action": "play", "uri": uri}
                    self.spotify_external = True
                    with self._state_lock:
                        if self._seek_stale(epoch):
                            return
                        self.current = track
                        self.playing = True
                    self.pos_ms = 0
                    self.start_clock(0)
                    self.load_lyrics(track, background=True)
                    self.push_status()
                    return

                if self.spotify_external:
                    self.spotify_control = {"action": "stop"}
                    self.spotify_external = False
                provider = self.providers.get(track.get("source", "local"))
                path = provider.resolve(track) if provider else ""
                fallback_loose, used_fallback = False, False
                # QQ 直链偶发 HTTP 失败，但同一首歌网易云往往有可播版本：按歌名+歌手回退。
                if not path and track.get("source") == "qq":
                    if self._seek_stale(epoch):
                        return
                    path, fallback_loose = self._resolve_from_netease(track)
                    used_fallback = bool(path)
                if self._seek_stale(epoch):
                    return  # 下载期间用户已手动切歌，丢弃这次结果
                if path:
                    track["path"] = path
                    with self._state_lock:
                        if self._seek_stale(epoch):
                            return
                        self.current = track
                        self.playing = True
                    self.pos_ms = 0
                    self.start_clock(0)
                    self.load_lyrics(track, background=True)
                    if used_fallback:
                        version = "网易云相似版本（可能非原唱）" if fallback_loose else "网易云版本"
                        self.set_hint(f"「{track.get('title', '')}」QQ 播放失败，已改用{version}播放",
                                      ERROR_HINT_TTL_SEC)
                    self.push_status()
                    self._prefetch_next()
                    return
                reason = provider.hint() if provider else "未知音源"
                last_reason = f"「{track.get('title', '')}」播放失败：{reason}"
                self.set_hint(f"{last_reason}，已跳过并继续播放", ERROR_HINT_TTL_SEC)
                log(self.current_hint())
                self.push_status()

            if self._seek_stale(epoch):
                return
            candidate = self._next_playable(track, skip)
            if candidate is None:
                # 全部失败：保留最后一个具体原因（如会员限制），比笼统提示更有用。
                self.set_hint(last_reason or "播放列表中没有可播放的曲目", ERROR_HINT_TTL_SEC)
                self.push_status()
                return
            track = candidate

    def _fallback_search(self, provider: Any, query: str) -> list[Any]:
        """兜底搜索：网易云没在设置里启用时直接走公开接口，不受 enabled 开关限制。"""
        if getattr(provider, "enabled", lambda: True)():
            return provider.search(query)
        try:
            return provider._search(query)
        except Exception as exc:  # noqa: BLE001 - 回退失败不影响原错误处理
            log(f"netease fallback search failed: {type(exc).__name__}")
            return []

    def _fallback_resolve(self, provider: Any, track: Track) -> str:
        """兜底取直链：同上，未启用时绕过公开方法的 enabled 检查。"""
        if getattr(provider, "enabled", lambda: True)():
            return provider.resolve(track)
        try:
            return provider._resolve(track)
        except Exception as exc:  # noqa: BLE001
            log(f"netease fallback resolve failed: {type(exc).__name__}")
            return ""

    def _resolve_from_netease(self, track: Track) -> tuple[str, bool]:
        """QQ 不可播时从网易云找同一首歌的可播直链。

        返回 (直链, 是否宽松匹配)。严格轮要求歌名一致且歌手有交集；若整首歌在
        网易云只有同名不同版本（翻唱/现场版等），宽松轮去掉歌名括号后缀后再试，
        并通过第二个返回值让界面明确提示「可能非原唱」，不悄悄张冠李戴。
        """
        provider = self.providers.get("netease")
        if not provider or not (hasattr(provider, "search") or hasattr(provider, "_search")):
            return "", False
        title = str(track.get("title", "")).strip()
        artist = str(track.get("artist", "")).strip()
        if not title:
            return "", False
        query = " ".join(part for part in (title, artist) if part)
        results = self._fallback_search(provider, query)

        def norm(value: Any) -> str:
            return re.sub(r"\s+", "", str(value or "")).casefold()

        def without_suffix(value: Any) -> str:
            return re.sub(r"[（(][^）)]*[）)]", "", norm(value))

        wanted_title = norm(title)
        wanted_loose = without_suffix(title)
        wanted_artist = norm(artist)
        for strict in (True, False):
            for candidate in results:
                if not isinstance(candidate, dict):
                    continue
                if strict:
                    if norm(candidate.get("title")) != wanted_title:
                        continue
                elif without_suffix(candidate.get("title")) != wanted_loose:
                    continue
                if strict and wanted_artist:
                    candidate_artist = norm(candidate.get("artist"))
                    if candidate_artist and \
                            wanted_artist not in candidate_artist and candidate_artist not in wanted_artist:
                        continue
                path = self._fallback_resolve(provider, candidate)
                if path:
                    log(f"qq track '{title}' fell back to netease id={candidate.get('id', '')} "
                        f"(strict={strict})")
                    return path, not strict
        return "", False

    def _next_playable(self, failed: Track, skip: set[str]) -> Track | None:
        """从失败曲目往后找下一首可播曲目；顺序模式失败也回绕，避免末尾停播。"""
        skip.add(str(failed.get("id", "")))
        self._shuffle_next_id = ""  # 随机预选可能正好指向刚失败的曲目，顺延后重新选
        tracks = getattr(self, "tracks", []) or []
        failed_id = str(failed.get("id", ""))
        index = next((i for i, t in enumerate(tracks)
                      if str(t.get("id", "")) == failed_id), -1)
        if index < 0:
            return None
        for offset in range(1, len(tracks) + 1):
            candidate = tracks[(index + offset) % len(tracks)]
            if str(candidate.get("id", "")) in skip or self._is_unplayable(candidate):
                continue
            return candidate
        return None

    def _prefetch_next(self) -> None:
        """播放后后台预取下一首音频：慢网络下点歌也能命中缓存、立即切歌。"""
        mode = getattr(self, "play_mode", "sequence")
        tracks = getattr(self, "tracks", []) or []
        current = getattr(self, "current", None)
        if not tracks or not current:
            return
        if mode == "shuffle":
            # 随机模式：预先选定下一首并记住，点「下一首」时直接用这个结果，
            # 于是随机播放也能命中预取缓存，不必在点击时临时下载。
            choices = [t for t in tracks
                       if t["id"] != current["id"] and not self._is_vip_locked(t)]
            if not choices:
                return
            target = random.choice(choices)
            self._shuffle_next_id = str(target["id"])
        else:
            index = next((i for i, t in enumerate(tracks) if t["id"] == current["id"]), -1)
            if index < 0:
                return
            target_index = index + 1
            if target_index >= len(tracks):
                if mode != "loop":
                    return
                target_index = 0
            target = tracks[target_index]
        if self._is_vip_locked(target):
            return
        tid = str(target.get("id", ""))
        if getattr(self, "_prefetching", "") == tid:
            return
        provider = self.providers.get(target.get("source", ""))
        if not provider or not hasattr(provider, "resolve"):
            return
        self._prefetching = tid

        def work() -> None:
            try:
                provider.resolve(target)
            except Exception as exc:  # noqa: BLE001 - 预取失败不影响正在播的歌
                log(f"prefetch failed for {target.get('title', '')}: {type(exc).__name__}")
            finally:
                if getattr(self, "_prefetching", "") == tid:
                    self._prefetching = ""

        threading.Thread(target=work, name="prefetch", daemon=True).start()

    def toggle(self) -> None:
        if not self.current:
            return
        self.playing = not self.playing
        if self.playing:
            self.resume_clock()
        else:
            self.pause_clock()
        self.push_status()

    def stop(self) -> None:
        with self._state_lock:
            self._seek_epoch = getattr(self, "_seek_epoch", 0) + 1  # 作废正在下载的旧顺延
            self.playing = False
            self.current = None
        self.stop_clock()
        self.pos_ms = 0
        self.load_lyrics(None)
        self.push_status()

    def next_track(self) -> None:
        self._step(1)

    def prev_track(self) -> None:
        self._step(-1)

    def set_play_mode(self, value: str) -> None:
        """顺序 / 随机 / 循环；cycle 按固定顺序轮换并持久化。"""
        modes = ("sequence", "shuffle", "loop")
        labels = {"sequence": "顺序播放", "shuffle": "随机播放", "loop": "循环播放"}
        current = getattr(self, "play_mode", "sequence")
        if value == "cycle":
            value = modes[(modes.index(current) + 1) % len(modes)] if current in modes else modes[0]
        if value not in modes:
            return
        self.play_mode = value
        ui = getattr(self, "ui_settings", {})
        ui["play_mode"] = value
        self.ui_settings = ui
        try:
            saved = load_json(SETTINGS_PATH, {})
            saved.setdefault("ui", {})["play_mode"] = value
            save_json(SETTINGS_PATH, saved)
            self.settings = saved
            for provider in self.providers.values():
                provider.settings = saved
        except Exception as exc:  # noqa: BLE001
            log(f"cannot persist play mode: {exc}")
        self.set_hint(f"播放模式：{labels[value]}", 3.0, panel_only=True)
        self.push_status()

    def _step(self, direction: int) -> None:
        if not self.tracks:
            return
        # 自动切歌只在可播曲目间移动；QQ 会员曲可借网易云播放，不再一律跳过。
        playable = [t for t in self.tracks if not self._is_unplayable(t)]
        if not playable:
            self.set_hint("当前列表的曲目都需要会员，无可播放曲目", ERROR_HINT_TTL_SEC)
            self.push_status()
            return
        index = next((i for i, t in enumerate(playable) if self.current and t["id"] == self.current["id"]), -1)
        mode = getattr(self, "play_mode", "sequence")
        if mode == "shuffle" and direction > 0:
            # 随机模式：优先用后台预取时选定的曲目（点歌时直接命中缓存）。
            preferred = getattr(self, "_shuffle_next_id", "")
            self._shuffle_next_id = ""
            pick = next((i for i, t in enumerate(playable)
                         if t["id"] == preferred and i != index), -1)
            if pick < 0:
                choices = [i for i in range(len(playable)) if i != index]
                pick = random.choice(choices) if choices else 0
            index = pick
        elif mode == "loop":
            index = (index + direction) % len(playable)
        else:
            # 顺序模式：到头/到尾就停住，和循环模式区分开。
            target = max(0, min(len(playable) - 1, index + direction))
            if target == index:
                self.set_hint("已到列表末尾" if direction > 0 else "已到列表开头", 3.0, panel_only=True)
                self.push_status()
                return
            index = target
        self.play_track(playable[index])

    def set_volume(self, value: float, persist: bool = True) -> None:
        self.volume = max(0.0, min(1.0, value))
        if persist:
            current = load_json(SETTINGS_PATH, {})
            ui = current.setdefault("ui", {})
            ui["default_volume"] = round(self.volume, 3)
            save_json(SETTINGS_PATH, current)
            self.settings = current
            for provider in self.providers.values():
                provider.settings = current

    # ---------- 搜索 / 收藏 ----------
    def search(self, query: str, source: str | None = None) -> None:
        if source and source in self.providers:
            self.current_source = source
        self.account_favorite_ids.clear()
        provider = self.providers[self.current_source]
        self.tracks = [Track(item) for item in provider.search(query)]
        self.last_hint = provider.hint()

    def show_all(self, source: str | None = None) -> None:
        if source and source in self.providers:
            self.current_source = source
        self.account_favorite_ids.clear()
        provider = self.providers[self.current_source]
        self.tracks = [Track(item) for item in provider.all()]
        self.last_hint = provider.hint()

    def show_favorites(self, source: str | None = None) -> None:
        if source and source in self.providers:
            self.current_source = source
        # 选中 QQ 且已登录时，先拉账号「我喜欢」；本地收藏始终保留并合并。
        account: list[Track] = []
        self.last_hint = ""
        if self.current_source == "qq":
            provider = self.providers["qq"]
            account = [Track(item) for item in provider.user_favorites()]
            self.last_hint = provider.hint()
        self.account_favorite_ids = {track["id"] for track in account}
        merged: dict[str, Track] = {track["id"]: track for track in account}
        for track in self.tracks:
            if track["id"] in self.favorites:
                merged.setdefault(track["id"], track)
        for track_id, track in self.favorite_tracks.items():
            merged.setdefault(track_id, track)
        self.tracks = list(merged.values())

    def toggle_favorite(self, track_id: str | None = None) -> None:
        target = track_id or (self.current.get("id") if self.current else "")
        if not target:
            return
        if target in self.favorites or target in self.favorite_tracks:
            self.favorites.discard(target)
            self.favorite_tracks.pop(target, None)
        else:
            track = next((t for t in self.tracks if t["id"] == target), None) or self.current
            if track:
                self.favorite_tracks[target] = Track(track)
            else:
                self.favorites.add(target)
        save_json(FAVORITES_PATH, list(self.favorite_tracks.values()) + sorted(self.favorites))

    # ---------- HTTP 配套窗口 ----------
    def snapshot(self) -> dict[str, Any]:
        track = self.current
        marked = self.favorites | getattr(self, "account_favorite_ids", set())
        for item in LOGIN.snapshot():
            if item["state"] == "ok" and item["name"] not in self._applied_logins:
                self.reload_settings()
                self._applied_logins.add(item["name"])
        return {
            "state": "playing" if self.playing else ("paused" if track else "stopped"),
            "title": track.get("title", "") if track else "",
            "artist": track.get("artist", "") if track else "",
            "source": track.get("source", "") if track else "",
            "volume": self.volume,
            "hint": self.current_hint(),
            "error": self.current_error(),
            "lyric": getattr(self, "lyric_line", ""),
            "lyric_progress": getattr(self, "lyric_progress", 0.0),
            "play_mode": getattr(self, "play_mode", "sequence"),
            "pos_ms": getattr(self, "pos_ms", 0),
            "settings": dict(getattr(self, "ui_settings", {})),
            "library_path": getattr(self, "settings", {}).get("library_path", ""),
            "current_source": self.current_source,
            "providers": [
                {"name": name, "enabled": bool(p.credential().get("enabled")) if name != "local" else True,
                 "hint": p.hint()}
                for name, p in self.providers.items()
            ],
            "logins": LOGIN.snapshot(),
            "qq_account": getattr(self.providers.get("qq"), "account_info", {}),
            "vip": self.providers[self.current_source].vip_status() if self.current_source in self.providers
                   else {"label": "", "is_vip": False, "known": False},
            "spotify": SPOTIFY.status(),
            "spotify_external": self.spotify_external,
            "tracks": [
                {
                    "id": t.get("id", ""),
                    "label": ("★ " if t.get("id") in marked else "   ")
                             + ("[会员] " if t.get("vip") else "") + Track(t).label,
                    "vip": bool(t.get("vip")),
                }
                for t in self.tracks
            ],
        }

    def handle_action(self, action: str, query: dict[str, list[str]]) -> None:
        value = query.get("value", [""])[0]
        source = query.get("source", [None])[0]
        if action == "search":
            self.search(value, source)
        elif action == "all":
            self.show_all(source)
        elif action == "favorites":
            self.show_favorites(source)
        elif action == "playlist":
            provider = self.providers.get(source or "")
            if provider and hasattr(provider, "playlist_tracks"):
                self.current_source = source or "local"
                self.tracks = [Track(item) for item in provider.playlist_tracks(value)]
                self.last_hint = provider.hint()
            else:
                self.set_hint("该平台不支持按歌单 ID 读取", ERROR_HINT_TTL_SEC)
        elif action == "play":
            track_id = query.get("id", [""])[0]
            match = next((t for t in self.tracks if t["id"] == track_id), None)
            if match:
                self.play_track(match, explicit=True)
        elif action == "toggle":
            if self.spotify_external:
                self.spotify_control = {"action": "toggle"}
            else:
                self.toggle()
        elif action == "next":
            if self.spotify_external:
                self.spotify_control = {"action": "next"}
            else:
                self.next_track()
        elif action == "prev":
            if self.spotify_external:
                self.spotify_control = {"action": "prev"}
            else:
                self.prev_track()
        elif action == "stop":
            if self.spotify_external:
                self.spotify_control = {"action": "stop"}
            else:
                self.stop()
        elif action == "favorite":
            self.toggle_favorite(value)
        elif action == "volume":
            # value= 绝对音量（网页滑块）；delta= 相对增量（游戏内 +/- 按钮与热键）。
            try:
                if "delta" in query:
                    self.set_volume(self.volume + float(query["delta"][0]))
                elif value:
                    self.set_volume(float(value))
            except (TypeError, ValueError):
                pass
            self.push_status()
        elif action == "mode":
            self.set_play_mode(query.get("value", ["cycle"])[0])
        elif action == "save_settings":
            self._save_settings(query)
        elif action == "settings":
            self._save_ui_settings(query)
        elif action == "login":
            if source == "spotify":
                _, message = SPOTIFY.begin()
                self.last_hint = message
            elif not LOGIN.start(source or ""):
                self.set_hint(f"不支持自动登录的平台: {source}", ERROR_HINT_TTL_SEC)
            else:
                self.last_hint = f"已打开{source}登录窗口，登录完成后自动保存 cookie"
        elif action == "open_player":
            webbrowser.open(f"http://{HOST}:{UI_PORT}/api/spotify/player")

    def _save_settings(self, query: dict[str, list[str]]) -> None:
        """从 UI 表单更新 providers 配置并落盘；只接受已知键与字符串值。"""
        allowed = {
            "library_path",
            "netease.enabled", "netease.cookie",
            "qq.enabled", "qq.cookie",
            "spotify.enabled", "spotify.client_id", "spotify.client_secret", "spotify.redirect_uri",
            "apple.enabled", "apple.country",
        }
        current = load_json(SETTINGS_PATH, {"library_path": "", "providers": {}})
        providers = current.setdefault("providers", {})
        for key, values in query.items():
            if key not in allowed or not values:
                continue
            text = values[0].strip()
            if key == "library_path":
                current["library_path"] = text
                continue
            section, field = key.split(".", 1)
            node = providers.setdefault(section, {})
            if field == "enabled":
                node[field] = text.lower() in {"1", "true", "on", "yes"}
            else:
                node[field] = text
        save_json(SETTINGS_PATH, current)
        self.reload_settings()
        self.last_hint = "配置已保存，切换平台后生效。"

    def _save_ui_settings(self, query: dict[str, list[str]]) -> None:
        """原生设置层：UI/歌词/平台开关写 settings.json，并立刻推送给插件。"""
        allowed = {
            "mute_game_music", "lyric_subtitle", "show_panel_on_start", "auto_start_bridge",
            "lyric_position", "netease.enabled", "qq.enabled", "spotify.enabled", "apple.enabled",
            "volume", "library_path", "play_mode", "lyric_translation", "lyric_color",
        }
        current = load_json(SETTINGS_PATH, {"providers": {}})
        ui = current.setdefault("ui", {})
        providers = current.setdefault("providers", {})
        for key, values in query.items():
            if key not in allowed or not values:
                continue
            text = values[0].strip()
            if key == "lyric_position":
                ui[key] = "bottom" if text == "bottom" else "top"
            elif key == "play_mode":
                ui[key] = text if text in ("sequence", "shuffle", "loop") else "sequence"
                self.play_mode = ui[key]
            elif key == "lyric_color":
                ui[key] = text.upper() if re.fullmatch(r"[0-9A-Fa-f]{6}", text) else "F0E8D6"
            elif key == "library_path":
                current["library_path"] = text
            elif key == "volume":
                try:
                    self.set_volume(float(text))
                except (TypeError, ValueError):
                    pass
            elif "." in key:
                section, field = key.split(".", 1)
                providers.setdefault(section, {})[field] = text.lower() in {"1", "true", "on", "yes"}
            else:
                ui[key] = text.lower() in {"1", "true", "on", "yes"}
        save_json(SETTINGS_PATH, current)
        self.reload_settings()
        self.set_hint("设置已保存并生效", 8.0, panel_only=True)
        self.push_status()


APP = MusicApp()


def _prime_vip_status() -> None:
    """后台预热各平台会员状态：UI 每 1.5s 轮询 snapshot() 时只读缓存，
    绝不在 UI 线程上发外网请求（否则网络慢会让播放器面板「未响应」）。"""
    for p in APP.providers.values():
        prime = getattr(p, "prime_vip_status", None)
        if not prime:
            continue
        try:
            prime()
        except Exception as exc:  # noqa: BLE001 - 预热失败不影响启动
            log(f"vip prime failed for {getattr(p, 'name', '?')}: {exc}")


class IpcHandler(socketserver.StreamRequestHandler):
    def handle(self) -> None:
        APP.register(self.connection)
        try:
            for raw in self.rfile:
                touch()
                line = raw.decode("utf-8", errors="replace").strip()
                if not line:
                    continue
                try:
                    message = json.loads(line)
                    if isinstance(message, dict):
                        APP.on_plugin_message(message)
                except json.JSONDecodeError as exc:
                    log(f"bad IPC message: {exc}")
        except OSError:
            pass
        finally:
            APP.unregister(self.connection)


class IpcServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


PAGE = """<!doctype html>
<meta charset="utf-8">
<title>MusicPlayer 配套窗口</title>
<style>
 body{font:14px "Microsoft YaHei UI",system-ui;background:linear-gradient(135deg,rgba(12,13,17,.94),rgba(27,30,39,.88));color:#e8ecf2;margin:0;padding:18px;max-width:960px;min-height:100vh}
 .row{display:flex;gap:8px;margin-bottom:10px;align-items:center;flex-wrap:wrap}
 input,select,button{padding:7px 12px;font-size:14px;background:rgba(37,40,49,.92);border:1px solid #404454;color:#e8ecf2;border-radius:10px;outline:none}
 button{cursor:pointer}
 button:hover{background:#353a46}
 #list{height:300px;overflow:auto;background:rgba(20,22,28,.72);border:1px solid #3a3e4c;border-radius:14px}
 .item{padding:7px 12px;border-bottom:1px solid rgba(255,255,255,.06);cursor:pointer}
 .item:hover{background:rgba(88,150,220,.24)}
 .current{background:rgba(88,150,220,.36)!important}
 #status{margin-top:10px;padding:10px 12px;background:rgba(28,30,38,.82);border:1px solid #3a3e4c;border-radius:14px}
 .hint{color:#f0a98c;font-size:12px;margin-top:4px}
 details{margin-top:14px;background:rgba(28,30,38,.82);border:1px solid #3a3e4c;padding:12px;border-radius:14px}
 summary{cursor:pointer;font-weight:600}
 .grid{display:grid;grid-template-columns:110px 1fr;gap:6px;margin-top:8px;align-items:center}
 .grid label{font-size:12px;color:#a8aebc}
 .plats{display:flex;gap:6px;flex-wrap:wrap;margin-top:6px}
 .plat{font-size:12px;padding:4px 10px;border-radius:12px;background:#2a2d36;cursor:pointer;border:1px solid #404454}
 .plat.on{background:rgba(88,150,220,.34)}
 .plat.off{background:#302629}
</style>
<h3>MusicPlayer 配套窗口</h3>
<div class="row">
 <select id="source" onchange="act('all')"></select>
 <input id="q" placeholder="搜索（回车提交）" style="flex:1" onkeydown="if(event.key==='Enter')act('search')">
 <button onclick="act('search')">搜索</button>
 <button onclick="act('all')">全部</button>
 <button onclick="act('favorites')">收藏</button>
 <button onclick="act('favorites',{source:'qq'})">QQ收藏</button>
</div>
<div class="plats" id="plats"></div>
<div class="row">
 <button onclick="act('login',{source:'netease'})">登录网易云</button>
 <button onclick="act('login',{source:'qq'})">登录 QQ 音乐</button>
 <button onclick="act('login',{source:'spotify'})">登录 Spotify</button>
 <button onclick="act('open_player')">打开 Spotify 播放器</button>
 <span id="logins" class="hint"></span>
</div>
<div class="row">
 <button onclick="act('prev')">上一首</button>
 <button onclick="act('toggle')">播放/暂停</button>
 <button onclick="act('next')">下一首</button>
 <button onclick="act('stop')">停止</button>
 <button onclick="act('favorite')">收藏/取消</button>
 <button id="modeBtn" onclick="act('mode',{value:'cycle'})">顺序</button>
 <label>音量 <input id="vol" type="range" min="0" max="1" step="0.05" onchange="setVolume(this.value)"></label>
</div>
<div id="list"></div>
<div id="status"></div>
<details>
 <summary>平台凭据配置（保存在本机 bridge/settings.json）</summary>
 <div class="grid">
  <label>本地曲库目录</label><input id="library_path" placeholder="C:/Users/Admin/Music">
  <label>网易云</label><div><label><input type="checkbox" id="netease.enabled"> 启用</label> Cookie: <input id="netease.cookie" style="width:70%"></div>
  <label>QQ 音乐</label><div><label><input type="checkbox" id="qq.enabled"> 启用</label> Cookie: <input id="qq.cookie" style="width:70%"></div>
  <label>Spotify</label><div><label><input type="checkbox" id="spotify.enabled"> 启用</label> Client ID: <input id="spotify.client_id" style="width:35%"> Secret: <input id="spotify.client_secret" style="width:25%" type="password"> 回调: <input id="spotify.redirect_uri" style="width:30%" value="http://127.0.0.1:17322/api/spotify/callback"></div>
  <label>Apple 地区</label><div><label><input type="checkbox" id="apple.enabled"> 启用</label> country: <input id="apple.country" value="us" style="width:60px"></div>
 </div>
 <div class="row" style="margin-top:10px"><button onclick="saveSettings()">保存配置</button><span class="hint">仅保存在本机；游戏 DLL 不接触凭据。</span></div>
</details>
<details>
 <summary>播放器设置（歌词 / 字幕 / 音量 / 启动行为）</summary>
 <div class="grid">
  <label>静音游戏 BGM</label><div><input type="checkbox" id="ui.mute_game_music"> 播放时静音游戏音乐总线</div>
  <label>歌词字幕</label><div><input type="checkbox" id="ui.lyric_subtitle"> 用游戏原生风格字幕显示歌词</div>
  <label>字幕位置</label><select id="ui.lyric_position"><option value="top">屏幕上方</option><option value="bottom">屏幕下方</option></select>
  <label>随游戏显示面板</label><div><input type="checkbox" id="ui.show_panel_on_start"> 启动游戏时显示</div>
  <label>随游戏启动桥接</label><div><input type="checkbox" id="ui.auto_start_bridge"> 关闭后需手动运行 bridge.py</div>
  <label>中文翻译</label><div><input type="checkbox" id="ui.lyric_translation"> 在原文下方显示中文翻译</div>
  <label>歌词颜色</label><input id="ui.lyric_color" placeholder="F0E8D6">
 </div>
 <div class="row" style="margin-top:10px"><button onclick="saveUiSettings()">保存播放器设置</button><span class="hint">默认音量当前为 <span id="ui_default_vol"></span>，用上方音量条调整即自动保存。</span></div>
</details>
<script>
let snapshot={tracks:[],current_source:'local',providers:[]};
const SOURCES=['local','netease','qq','spotify','apple'];
function act(a,extra){
  const q=new URLSearchParams({value:document.getElementById('q').value,source:document.getElementById('source').value});
  if(extra) for(const k in extra) q.set(k,extra[k]);
  fetch('/api/'+a+'?'+q.toString(),{method:'POST'}).then(refresh);
}
function setVolume(v){fetch('/api/volume?value='+encodeURIComponent(v),{method:'POST'}).then(refresh)}
function saveUiSettings(){
  const q=new URLSearchParams();
  ['mute_game_music','lyric_subtitle','show_panel_on_start','auto_start_bridge','lyric_translation'].forEach(k=>q.set(k,document.getElementById('ui.'+k).checked?'1':'0'));
  q.set('lyric_position',document.getElementById('ui.lyric_position').value);
  q.set('lyric_color',document.getElementById('ui.lyric_color').value||'F0E8D6');
  fetch('/api/settings?'+q.toString(),{method:'POST'}).then(refresh);
}
function saveSettings(){
  const q=new URLSearchParams();
  document.querySelectorAll('#library_path,#netease\\.cookie,#qq\\.cookie,#spotify\\.client_id,#spotify\\.client_secret,#spotify\\.redirect_uri,#apple\\.country').forEach(e=>q.set(e.id,e.value));
  ['netease','qq','spotify','apple'].forEach(n=>q.set(n+'.enabled',document.getElementById(n+'.enabled').checked?'1':'0'));
  fetch('/api/save_settings?'+q.toString(),{method:'POST'}).then(refresh);
}
function refresh(){fetch('/api/status').then(r=>r.json()).then(s=>{
  snapshot=s;
  const sel=document.getElementById('source');
  if(sel.options.length===0) for(const name of SOURCES){
    const o=document.createElement('option');o.value=name;o.textContent=name;sel.appendChild(o);
  }
  sel.value=s.current_source;
  document.getElementById('vol').value=s.volume;
  const ui=s.settings||{};
  for(const k of ['mute_game_music','lyric_subtitle','show_panel_on_start','auto_start_bridge','lyric_translation']){
    const el=document.getElementById('ui.'+k); if(el) el.checked=!!ui[k];
  }
  if(document.getElementById('ui.lyric_position')) document.getElementById('ui.lyric_position').value=ui.lyric_position||'top';
  if(document.getElementById('ui.lyric_color')) document.getElementById('ui.lyric_color').value=ui.lyric_color||'F0E8D6';
  if(document.getElementById('modeBtn')) document.getElementById('modeBtn').textContent=({sequence:'顺序',shuffle:'随机',loop:'循环'})[s.play_mode]||'顺序';
  document.getElementById('ui_default_vol').textContent=Math.round(s.volume*100)+'%';
  let loginText=(s.logins||[]).map(l=>l.label+': '+l.message).filter(x=>!x.endsWith(': ')).join(' | ');
  if(s.spotify) loginText+=(loginText?' | ':'')+'Spotify: '+(s.spotify.token?'已授权':(s.spotify.client_configured?'待授权':'需 client_id'));
  document.getElementById('logins').textContent=loginText;
  const plats=document.getElementById('plats');plats.innerHTML='';
  for(const p of (s.providers||[])){
    const d=document.createElement('div');d.className='plat '+(p.enabled?'on':'off');
    d.textContent=p.name+(p.enabled?' ✓':'');
    d.title=p.hint||'';d.onclick=()=>{document.getElementById('source').value=p.name;act('all')};
    plats.appendChild(d);
  }
  const list=document.getElementById('list');list.innerHTML='';
  for(const t of s.tracks){
    const d=document.createElement('div');d.className='item';d.textContent=t.label;
    d.onclick=()=>act('play',{id:t.id});list.appendChild(d);
  }
  const state={playing:'播放中',paused:'已暂停',stopped:'未播放'}[s.state];
  document.getElementById('status').innerHTML=
    '<b>'+state+'</b> '+s.title+' — '+s.artist+
    (s.lyric?'<div style="white-space:pre-line">'+s.lyric+'</div>':'')+
    (s.error?'<div class="hint">'+s.error+'</div>':(s.hint?'<div class="hint">'+s.hint+'</div>':''));
});}
refresh();setInterval(refresh,1500);
</script>
"""

SPOTIFY_PLAYER_PAGE = """<!doctype html>
<meta charset="utf-8">
<title>MusicPlayer · Spotify 播放器</title>
<style>
 body{font:14px system-ui;background:#181818;color:#f5f5f5;margin:0;padding:18px;max-width:560px}
 button{padding:7px 12px;margin-right:6px;cursor:pointer}
 #state{margin-top:12px;padding:10px;background:#242424;border-radius:6px}
 .hint{color:#bbb;font-size:12px}
</style>
<h3>Spotify 官方播放器</h3>
<div class="hint">音流由 Spotify Web Playback SDK 在本浏览器播放；游戏侧会在播放时静音原版 BGM。</div>
<div style="margin-top:10px">
 <button onclick="cmd('toggle')">播放/暂停</button>
 <button onclick="cmd('next')">下一首</button>
 <button onclick="cmd('prev')">上一首</button>
 <button onclick="cmd('stop')">停止</button>
</div>
<div id="state">正在连接…</div>
<script src="/spotify-player.js"></script>
<script>
let TOKEN='', sdkReady=false, player=null, deviceId='';
function post(p){return fetch(p,{method:'POST'}).then(r=>r.text())}
function cmd(a){if(!player)return;
 if(a==='toggle')player.togglePlay();else if(a==='next')player.nextTrack();
 else if(a==='prev')player.previousTrack();else player.pause();}
function boot(){
 if(!sdkReady||!TOKEN||player)return;
 player=new Spotify.Player({name:'Darkest Dungeon MusicPlayer',getOAuthToken:cb=>cb(TOKEN),volume:0.8});
 player.addListener('ready',({device_id})=>{
   deviceId=device_id;post('/api/spotify/device?value='+encodeURIComponent(device_id));
   document.getElementById('state').textContent='已连接 Spotify 设备: '+device_id;});
 player.addListener('not_ready',()=>{document.getElementById('state').textContent='设备离线';});
 player.addListener('authentication_error',()=>{document.getElementById('state').textContent='授权失败，请重新登录 Spotify';});
 player.addListener('player_state_changed',s=>{
   if(!s)return;const t=s.track_window.current_track;
   const q=new URLSearchParams({playing:(!s.paused)?'1':'0',title:t.name,artist:t.artists.map(a=>a.name).join(', '),pos:String(Math.round(s.position||0))});
   post('/api/spotify/state?'+q.toString());
 });
 player.connect();
 setInterval(async()=>{
   const c=await fetch('/api/spotify/control').then(r=>r.json());
   if(typeof c.volume==='number') player.setVolume(Math.max(0,Math.min(1,c.volume)));
   if(!c.action)return;
   if(c.action==='play') post('/api/spotify/play?uri='+encodeURIComponent(c.uri));
   else cmd(c.action);
 },1000);
}
window.onSpotifyWebPlaybackSDKReady=()=>{sdkReady=true;boot()};
fetch('/api/spotify/access_token').then(r=>r.json()).then(j=>{TOKEN=j.access_token||'';boot();});
</script>
"""

SPOTIFY_CALLBACK_PAGE = """<!doctype html><meta charset="utf-8">
<h3>Spotify 授权完成</h3><p id="m">请稍候…</p>
<script>
fetch('/api/status').then(r=>r.json()).then(s=>{
 document.getElementById('m').textContent=(s.spotify&&s.spotify.token)?'可以关闭这个页面，回到游戏控制台播放了。':'授权未完成，请回控制台重试。';
});
</script>
"""


class UiHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt: str, *args: Any) -> None:
        pass

    def _send(self, body: str, content_type: str = "text/plain; charset=utf-8") -> None:
        data = body.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self) -> None:  # noqa: N802
        touch()
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        query = urllib.parse.parse_qs(parsed.query)
        if path == "/api/status":
            self._send(json.dumps(APP.snapshot(), ensure_ascii=False), "application/json; charset=utf-8")
        elif path == "/api/spotify/callback":
            ok, message = SPOTIFY.callback(query.get("code", [""])[0], query.get("state", [""])[0])
            log(f"Spotify callback: {message}")
            APP.reload_settings()
            self._send(SPOTIFY_CALLBACK_PAGE, "text/html; charset=utf-8")
        elif path == "/api/spotify/access_token":
            self._send(json.dumps({"access_token": SPOTIFY.access_token()}), "application/json; charset=utf-8")
        elif path == "/api/spotify/control":
            control = dict(APP.spotify_control)
            APP.spotify_control = {}
            # 音量随每次轮询下发，避免音量命令覆盖待执行的播放/切歌命令。
            control["volume"] = APP.volume
            self._send(json.dumps(control), "application/json; charset=utf-8")
        elif path == "/api/spotify/player":
            self._send(SPOTIFY_PLAYER_PAGE, "text/html; charset=utf-8")
        elif path == "/spotify-player.js":
            self._send((HERE / "spotify-player.js").read_text(encoding="utf-8"), "application/javascript; charset=utf-8")
        else:
            self._send(PAGE, "text/html; charset=utf-8")

    def do_POST(self) -> None:  # noqa: N802
        touch()
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path
        query = urllib.parse.parse_qs(parsed.query)
        if path == "/api/spotify/device":
            APP.spotify_device = query.get("value", [""])[0]
            log("Spotify SDK device registered")
        elif path == "/api/spotify/state":
            playing = query.get("playing", ["0"])[0] == "1"
            title = query.get("title", [""])[0]
            artist = query.get("artist", [""])[0]
            if "pos" in query:
                try:
                    APP.pos_ms = max(0, int(float(query["pos"][0])))
                except ValueError:
                    pass
            with APP._state_lock:
                APP.playing = playing
                if title:
                    APP.current = Track.make(f"spotify-sdk:{title}", title, artist, "spotify")
            APP.update_lyric()
            APP.push_status()
        elif path == "/api/spotify/play":
            uri = query.get("uri", [""])[0]
            if uri and APP.spotify_device:
                spotify_api("PUT", f"/me/player/play?device_id={urllib.parse.quote(APP.spotify_device)}", {"uris": [uri]})
        else:
            APP.handle_action(path.removeprefix("/api/"), query)
        self._send("ok")


def main() -> None:
    ipc = IpcServer((HOST, IPC_PORT), IpcHandler)
    ui = ThreadingHTTPServer((HOST, UI_PORT), UiHandler)
    # 后台预热会员状态缓存，避免 UI 首帧轮询 snapshot() 时同步发外网请求。
    threading.Thread(target=_prime_vip_status, name="vip-prime", daemon=True).start()

    def watchdog() -> None:
        while True:
            time.sleep(5)
            if time.monotonic() - LAST_ACTIVITY < IDLE_EXIT_SEC:
                continue
            with APP._conn_lock:
                connected = APP._conn is not None
            login_busy = any(item["state"] == "waiting" for item in LOGIN.snapshot()) or SPOTIFY.pending_count() > 0
            if connected or login_busy:
                touch()
                continue
            log(f"idle for {IDLE_EXIT_SEC}s without game plugin; exiting")
            ui.shutdown()
            return

    def expire_hints() -> None:
        # 15 秒错误到期后主动推一次状态，插件侧字幕/控制台无需等下一首歌才清空。
        while True:
            time.sleep(0.5)
            until = APP.hint_until
            if until and time.monotonic() >= until:
                APP.hint_until = 0.0
                APP.last_hint = ""
                APP.push_status()

    threading.Thread(target=ipc.serve_forever, daemon=True).start()
    threading.Thread(target=watchdog, daemon=True).start()
    threading.Thread(target=expire_hints, daemon=True).start()
    log(f"IPC listening on {HOST}:{IPC_PORT}")
    log(f"companion window: http://{HOST}:{UI_PORT}/ (legacy fallback)")
    try:
        ui.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        ipc.shutdown()
        ipc.server_close()
        ui.server_close()


if __name__ == "__main__":
    main()
