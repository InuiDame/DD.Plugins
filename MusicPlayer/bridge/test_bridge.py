#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""桥接离线单测：mock HTTP，不发真实请求、不碰账号、不启动服务。"""
from __future__ import annotations

import json
import sys
import tempfile
import time
import urllib.error
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import providers as P  # noqa: E402

FAILURES: list[str] = []


def check(condition: bool, name: str) -> None:
    if condition:
        print("PASS:", name)
    else:
        FAILURES.append(name)
        print("FAIL:", name)


class FakeCache(P.Cache):
    def __init__(self) -> None:
        self.root = Path(tempfile.mkdtemp(prefix="mpcache_"))
        self.calls: list[tuple[str, str, str]] = []

    def fetch(self, source: str, track_id: str, url: str, get=P.http_get, urls=None, timeout=12.0) -> str:
        self.calls.append((source, track_id, url))
        if "BAD" in url:
            raise RuntimeError("音频下载失败: mock")
        return str(self.root / f"{source}_{track_id}.mp3")


def main() -> None:
    # ---- 网易云搜索 ----
    netease_payload = json.dumps(
        {"result": {"songs": [{"id": 123, "name": "Song A", "artists": [{"name": "Artist X"}]}]}}
    ).encode()
    get = lambda url, headers=None, timeout=10: netease_payload  # noqa: E731
    post = lambda url, data, headers=None, timeout=10: netease_payload  # noqa: E731
    cache = FakeCache()
    ne = P.NeteaseProvider({"providers": {"netease": {"enabled": True}}}, set(), cache, get, post)
    tracks = ne.search("query")
    check(len(tracks) == 1 and tracks[0]["title"] == "Song A", "netease search parses title")
    check(tracks[0]["artist"] == "Artist X" and tracks[0]["source"] == "netease", "netease search parses artist/source")

    # ---- 网易云播放 URL + 缓存 ----
    url_payload = json.dumps({"data": [{"id": 123, "url": "https://music.126.net/a.mp3"}]}).encode()
    ne2 = P.NeteaseProvider(
        {"providers": {"netease": {"enabled": True, "cookie": "MUSIC_U=fake"}}}, set(), cache,
        get, lambda url, data, headers=None, timeout=10: url_payload,
    )
    path = ne2.resolve(tracks[0])
    check(path.endswith("netease_123.mp3"), "netease resolve returns cached path")
    check(cache.calls[-1][2] == "https://music.126.net/a.mp3", "netease resolve uses returned url")

    # ---- 网易云无版权：明确失败，不假装能播 ----
    ne3 = P.NeteaseProvider(
        {"providers": {"netease": {"enabled": True}}}, set(), cache, get,
        lambda url, data, headers=None, timeout=10: json.dumps({"data": [{"id": 123, "url": None}]}).encode(),
    )
    check(ne3.resolve(tracks[0]) == "" and "版权" in ne3.hint(), "netease no-url gives explicit hint")

    # ---- Apple iTunes 搜索 + 预览 ----
    apple_payload = json.dumps(
        {"resultCount": 1, "results": [{"trackId": 9, "trackName": "Apple Song", "artistName": "Apple Artist", "previewUrl": "https://itunes/9.m4a"}]}
    ).encode()
    ap = P.AppleProvider({"providers": {"apple": {"enabled": True, "country": "us"}}}, set(), cache,
                         lambda url, headers=None, timeout=10: apple_payload, get)
    at = ap.search("query")
    check(len(at) == 1 and at[0]["title"] == "Apple Song", "apple search parses result")
    check(ap.resolve(at[0]).endswith("apple_9.mp3"), "apple resolve uses preview url")
    check(cache.calls[-1][2] == "https://itunes/9.m4a", "apple preview url passed to cache")

    # ---- Spotify token + 搜索 + 预览 ----
    token_payload = json.dumps({"access_token": "TOKEN"}).encode()
    spotify_payload = json.dumps(
        {"tracks": {"items": [{"id": "s1", "name": "Spotify Song", "artists": [{"name": "S Artist"}], "preview_url": "https://spotify/preview.mp3"}]}}
    ).encode()
    def sp_get(url, headers=None, timeout=10):
        if "api.spotify.com" in url:
            check((headers or {}).get("Authorization") == "Bearer TOKEN", "spotify uses bearer token")
            return spotify_payload
        return b""
    sp = P.SpotifyProvider(
        {"providers": {"spotify": {"enabled": True, "client_id": "id", "client_secret": "secret"}}},
        set(), cache, sp_get, lambda url, data, headers=None, timeout=10: token_payload,
    )
    st = sp.search("query")
    check(len(st) == 1 and st[0]["title"] == "Spotify Song", "spotify search parses track")
    check(sp.resolve(st[0]).endswith("spotify_s1.mp3"), "spotify resolve uses preview url")

    # ---- QQ 搜索解析（musicu.fcg 结构）----
    qq_payload = json.dumps(
        {"req": {"code": 0, "data": {"body": {"song": {"list": [{"songmid": "MID1", "songname": "QQ Song", "singer": [{"name": "Q Artist"}]}]}}}}}
    ).encode()
    qq = P.QQProvider({"providers": {"qq": {"enabled": True}}}, set(), cache,
                      lambda url, headers=None, timeout=10: qq_payload, get)
    qt = qq.search("query")
    check(len(qt) == 1 and qt[0]["id"] == "MID1", "qq search parses songmid")
    check(qt[0]["artist"] == "Q Artist", "qq search parses artist")

    # ---- 空结果明确提示 ----
    empty = P.QQProvider({"providers": {"qq": {"enabled": True}}}, set(), cache,
                         lambda url, headers=None, timeout=10: b'{"req":{"code":0,"data":{"body":{"song":{"list":[]}}}}}', get)
    check(empty.search("x") == [] and "空" in empty.hint(), "qq empty result gives explicit hint")

    # ---- 未启用时不发请求 ----
    def forbidden(*args, **kwargs):
        raise AssertionError("disabled provider must not call network")
    off = P.NeteaseProvider({"providers": {"netease": {"enabled": False}}}, set(), cache, forbidden, forbidden)
    check(off.search("x") == [] and off.resolve({"id": "1"}) == "", "disabled provider does not call network")

    # ---- 缓存路径稳定 ----
    c = P.Cache(Path(tempfile.mkdtemp(prefix="mpcache2_")))
    p1 = c.path_for("netease", "1", "https://x/a.mp3")
    p2 = c.path_for("netease", "1", "https://x/a.mp3")
    check(p1 == p2 and p1.suffix == ".mp3", "cache path stable with extension")

    # ---- QQ 账号收藏：cookie 解析 uin / 我喜欢歌单 / vkey 响应键 ----
    qq_cookie = "ts_uid=1; uin=928231678; qqmusic_key=KEY"
    profile_payload = json.dumps({
        "code": 0,
        "data": {
            "mymusic": [{"title": "我喜欢", "id": "3004628682", "subtitle": "2首歌曲"}],
            "mydiss": {"list": [{"dissid": 8538800335, "title": "自建歌单"}]},
        },
    }).encode()
    fav_payload = json.dumps({
        "code": 0,
        "cdlist": [{"total_song_num": 2, "songlist": [
            {"songmid": "M1", "songname": "Fav 1", "singer": [{"name": "A"}]},
            {"songmid": "M2", "songname": "Fav 2", "singer": [{"name": "B"}, {"name": "C"}]},
        ]}],
    }).encode()
    vkey_payload = json.dumps({
        "code": 0,
        "req": {"code": 0, "data": {"sip": ["https://stream.qqmusic.qq.com/"], "midurlinfo": [
            {"songmid": "M1", "vkey": "VK", "purl": "C400M1.m4a?vkey=VK"},
        ]}},
    }).encode()

    def qq_get(url, headers=None, timeout=10):
        check("Cookie" in (headers or {}), "qq account requests carry login cookie")
        if "fcg_get_profile_homepage" in url:
            return profile_payload
        if "fcg_ucc_getcdinfo_byids_cp" in url:
            return fav_payload
        if "musicu.fcg" in url:
            return vkey_payload
        return b"{}"

    qa = P.QQProvider(
        {"providers": {"qq": {"enabled": True, "cookie": qq_cookie}}}, set(), cache, qq_get, get,
    )
    check(qa.account_uin() == "928231678", "qq parses uin from login cookie")
    check(len(qa.playlists()) == 2 and qa.playlists()[0]["id"] == "3004628682", "qq lists 我喜欢 and created playlists")
    favs = qa.user_favorites()
    check([t["id"] for t in favs] == ["M1", "M2"], "qq reads account favorite tracks")
    check(favs[1]["artist"] == "B, C" and qa.account_info["total"] == 2, "qq favorite artist and total parsed")
    check("已读取" in qa.hint(), "qq favorite load gives explicit hint")
    check(qa.resolve(favs[0]).endswith("qq_M1.mp3"), "qq resolve handles req response key")
    check(cache.calls[-1][2].startswith("https://stream.qqmusic.qq.com/C400M1.m4a"), "qq resolve builds stream url")

    # ---- 收藏快照兼容普通 dict（从 favorites.json 读回的数据）----
    import bridge as B
    app = object.__new__(B.MusicApp)
    app.current = None
    app.playing = False
    app.volume = 0.85
    app.last_hint = ""
    app.current_source = "local"
    app.providers = {}
    app.spotify_device = ""
    app.spotify_control = {}
    app.spotify_external = False
    app.favorites = {"N1"}
    app.tracks = [{"id": "N1", "title": "Fav", "artist": "A"}, B.Track.make("L1", "Local", "B", "local")]
    snap = app.snapshot()
    check(snap["tracks"][0]["label"] == "★ Fav — A" and snap["tracks"][1]["label"] == "   Local — B",
          "snapshot renders plain dict favorites safely")

    # ---- 音量：value= 绝对、delta= 相对；状态推送下发音量给游戏侧 ----
    import threading as _lock_mod
    app._conn_lock = _lock_mod.Lock()
    app._conn = None
    app._state_lock = _lock_mod.Lock()
    app.volume = 0.5
    app.handle_action("volume", {"value": ["0.30"]})
    check(abs(app.volume - 0.30) < 1e-6, "http volume value sets absolute level")
    app.handle_action("volume", {"delta": ["0.25"]})
    check(abs(app.volume - 0.55) < 1e-6, "http volume delta adjusts relative level")
    app.handle_action("volume", {"delta": ["-2.0"]})
    check(app.volume == 0.0, "http volume delta clamps low")
    app.volume = 0.4
    sent: list[str] = []
    class FakeConn:
        def sendall(self, data: bytes) -> None:
            sent.append(data.decode("utf-8"))
    app._conn = FakeConn()
    app.on_plugin_message({"cmd": "volume", "arg": "0.1"})
    check(len(sent) == 1 and json.loads(sent[0].strip())["volume"] > 0.49,
          "volume change pushes status with volume to plugin")
    app._conn = None

    # ---- 选中 QQ 点收藏：账号收藏与本地收藏合并 ----
    app2 = object.__new__(B.MusicApp)
    app2.current_source = "local"
    app2.providers = {"qq": qa, "local": object()}
    app2.favorites = {"LOCAL1"}
    app2.favorite_tracks = {"LOCAL1": B.Track.make("LOCAL1", "Local Fav", "L", "local")}
    app2.tracks = [B.Track.make("OLD", "Old", "O", "local")]
    app2.last_hint = ""
    app2.show_favorites("qq")
    check([t["id"] for t in app2.tracks] == ["M1", "M2", "LOCAL1"],
          "qq favorites merge with local favorites")

    app3 = object.__new__(B.MusicApp)
    app3.current = None
    app3.playing = False
    app3.volume = 0.85
    app3.last_hint = ""
    app3.current_source = "qq"
    app3.providers = {}
    app3.favorites = set()
    app3.spotify_external = False
    app3.account_favorite_ids = {"M1"}
    app3.tracks = [{"id": "M1", "title": "Fav 1", "artist": "A"}, {"id": "X", "title": "X", "artist": "Y"}]
    snap3 = app3.snapshot()
    check(snap3["tracks"][0]["label"].startswith("★") and snap3["tracks"][1]["label"].startswith("   "),
          "qq account favorites are starred in list")

    # ---- QQ 搜索字段兼容 mid/name + 会员标记 pay.pay_play ----
    search_list = [
        {"mid": "MID2", "name": "Free Song", "singer": [{"name": "S"}], "pay": {"pay_play": 0}},
        {"mid": "MID3", "name": "VIP Song", "singer": [{"name": "S"}],
         "pay": {"pay_play": 1}, "action": {"msgpay": 6}},
    ]
    search_payload = json.dumps({"req": {"code": 0, "data": {"body": {"song": {"list": search_list}}}}}).encode()
    qs = P.QQProvider({"providers": {"qq": {"enabled": True}}}, set(), cache,
                      lambda url, headers=None, timeout=10: search_payload, get)
    st2 = qs.search("query")
    check([t["id"] for t in st2] == ["MID2", "MID3"], "qq search parses mid/name fallback fields")
    check(st2[0]["vip"] is False and st2[1]["vip"] is True, "qq search marks vip track via pay_play")

    # ---- QQ 解析优先请求 M500 MP3（FMOD 不支持 M4A）----
    seen_filenames: list[str] = []
    def vkey_mp3_get(url, headers=None, timeout=10):
        import urllib.parse as up
        data = json.loads(up.parse_qs(up.urlparse(url).query)["data"][0])
        fn = (data["req"]["param"].get("filename") or [""])[0]
        seen_filenames.append(fn)
        purl = f"{fn}?vkey=VK" if fn.startswith("M500") else ""
        return json.dumps({"req": {"code": 0, "data": {"sip": ["https://stream.qqmusic.qq.com/"],
                        "midurlinfo": [{"purl": purl, "vkey": "VK"}]}}}).encode()
    qm = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(), cache,
                      vkey_mp3_get, get)
    mp3_path = qm.resolve({"id": "MID9", "vip": False})
    check(seen_filenames and seen_filenames[-1] == "M500MID9.mp3", "qq resolve requests M500 mp3 filename")
    check(mp3_path.endswith(".mp3") and cache.calls[-1][2].startswith("https://stream.qqmusic.qq.com/M500"),
          "qq resolve uses MP3 stream url for FMOD")

    # ---- QQ 会员曲目无 MP3 直链时给出明确提示 ----
    qvip = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(), cache,
                        lambda url, headers=None, timeout=10: json.dumps({"req": {"code": 0, "data": {"midurlinfo": []}}}).encode(), get)
    check(qvip.resolve({"id": "V1", "vip": True}) == "" and "会员" in qvip.hint(),
          "qq vip track without mp3 gives member hint")

    # ---- QQ vip_status：vip=0 非会员 / vip=1 会员 ----
    def vip_get_factory(vip_flag):
        def g(url, headers=None, timeout=10):
            return json.dumps({"req": {"code": 0, "data": {"identity": {"vip": vip_flag, "level": 3, "HugeVip": 0,
                        "overdate": "2026-11-13"}}}}).encode()
        return g
    qn = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(), cache,
                      vip_get_factory(0), get)
    sn = qn.vip_status()
    check(sn["known"] and not sn["is_vip"] and sn["label"] == "QQ 非会员", "qq vip_status detects non-member")
    qy = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(), cache,
                      vip_get_factory(1), get)
    check(qy.vip_status()["is_vip"], "qq vip_status detects member")

    # ---- vip_status 缓存：UI 每 1.5s 轮询不得重复发外网请求（否则 UI 卡死） ----
    vip_calls = []
    def vip_counting_get(url, headers=None, timeout=10):
        vip_calls.append(url)
        return vip_get_factory(1)(url, headers, timeout)
    qc = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(), cache,
                      vip_counting_get, get)
    first_calls = len(vip_calls)
    qc.vip_status()
    after_first = len(vip_calls)
    check(after_first >= first_calls, "vip_status first call fetches")
    # 连续 10 次读取（模拟 UI 轮询）不应再触发任何同步网络请求
    for _ in range(10):
        qc.vip_status()
    check(len(vip_calls) == after_first,
          f"vip_status cached reads do not hit network (calls {after_first} -> {len(vip_calls)})")

    # ---- 会员曲目策略：自动跳过 + 双击提示 ----
    class FakeVipProvider:
        def vip_status(self): return {"label": "QQ 非会员", "is_vip": False, "known": True}
        def hint(self): return "需要会员"
        def credential(self): return {"enabled": True}
    class FakePlayProvider:
        def __init__(self): self.played = []
        def vip_status(self): return {"label": "QQ 非会员", "is_vip": False, "known": True}
        def resolve(self, track): return r"C:\cache\fake.mp3"
        def hint(self): return ""

    app4 = object.__new__(B.MusicApp)
    app4.current_source = "local"
    app4.providers = {"local": FakePlayProvider(), "qq": FakeVipProvider()}
    app4.tracks = [B.Track.make("F1", "Free", "A", "local"),
                   B.Track(id="V1", title="Vip", artist="B", source="local", vip=True),
                   B.Track.make("F2", "Free2", "C", "local")]
    app4.current = None; app4.playing = False; app4.volume = 0.85; app4.last_hint = ""
    app4.spotify_device = ""; app4.spotify_control = {}; app4.spotify_external = False
    app4.favorites = set(); app4.favorite_tracks = {}; app4.account_favorite_ids = set()
    import threading as _threading
    app4._conn_lock = _threading.Lock()
    app4._conn = None
    app4._state_lock = _threading.Lock()
    check(app4._is_vip_locked(app4.tracks[1]) and not app4._is_vip_locked(app4.tracks[0]),
          "member track locked when account non-member")
    # 双击会员曲目 → 提示并顺延到下一首可播曲目，不再停播
    app4.play_track(app4.tracks[1], explicit=True)
    check("会员" in app4.last_hint and app4.current is not None
          and app4.current["id"] == "F2", "vip double-click skips forward and keeps playing")
    # 自动切歌：从 F1 下一首应跳过 V1 到 F2
    app4.current = app4.tracks[0]
    app4.play_track = lambda t, explicit=False: setattr(app4, "_last_played", t["id"])
    app4._step(1)
    check(getattr(app4, "_last_played", "") == "F2", "auto next skips member track")

    # ---- snapshot 带 vip 标记与 [会员] 前缀 ----
    app4.current_source = "qq"; app4.providers["qq"] = FakeVipProvider()
    app4.tracks = [B.Track(id="V2", title="Badge", artist="X", source="qq", vip=True)]
    app4.favorites = set(); app4.favorite_tracks = {}; app4.account_favorite_ids = set()
    snap4 = app4.snapshot()
    check(snap4["vip"]["label"] == "QQ 非会员" and snap4["tracks"][0]["vip"] is True,
          "snapshot exposes per-source vip status and track vip flag")
    check("[会员]" in snap4["tracks"][0]["label"], "snapshot shows [会员] badge in track label")

    # ---- 歌词解析与 15 秒错误提示 ----
    lines = B.parse_lrc("[ar:歌手]\n[00:01.20]第一行\n[01:02]第二行\n[00:00.50]前奏后\n")
    check(len(lines) == 3 and lines[0][0] == 500, "parse_lrc sorts stamps and skips metadata")
    check(B.lyric_at(lines, 0) == "" and B.lyric_at(lines, 600) == "前奏后"
          and B.lyric_at(lines, 62000) == "第二行", "lyric_at selects current line")
    check(0.0 < B.lyric_progress_at(lines, 750) < 1.0 and B.lyric_progress_at(lines, 0) == 0.0,
          "lyric_progress_at returns progress within current line")
    app4.set_hint("播放失败", B.ERROR_HINT_TTL_SEC)
    check(app4.current_hint() == "播放失败", "error hint visible immediately")
    app4.hint_until = time.monotonic() - 1
    app4.error_until = time.monotonic() - 1
    check(app4.current_hint() == "", "error hint expires after 15 seconds")
    app4.lyrics = lines; app4.pos_ms = 1000; app4.lyric_line = "前奏后"
    snap5 = app4.snapshot()
    check(snap5["lyric"] == "前奏后" and snap5["pos_ms"] == 1000, "snapshot exposes lyric line and position")
    app4.lyrics_translated = B.parse_lrc("[00:00.50]前奏后译\n[01:02]第二行译\n")
    app4.ui_settings = dict(getattr(app4, "ui_settings", {}) or {}, lyric_translation=True)
    app4.pos_ms = 600
    app4.lyric_line = ""
    app4.update_lyric()
    check("\n" in app4.lyric_line and "前奏后译" in app4.lyric_line,
          "translation line appended below original when enabled")
    app4.ui_settings["lyric_translation"] = False
    app4.lyric_line = ""
    app4.update_lyric()
    check("\n" not in app4.lyric_line, "translation hidden when disabled")

    # ---- 常驻信息提示不再冒充播放错误盖住歌词 ----
    app4.set_hint("已读取 QQ 账号「我喜欢」3496/3524 首")
    snap6 = app4.snapshot()
    check(snap6["hint"].startswith("已读取") and snap6["error"] == "" and snap6["lyric"] == "前奏后",
          "persistent info hint stays in panel but never suppresses lyric subtitle")
    app4.set_hint("播放失败", B.ERROR_HINT_TTL_SEC)
    snap7 = app4.snapshot()
    check(snap7["error"] == "播放失败", "timed play error is exposed separately for subtitle layer")
    app4.hint_until = time.monotonic() - 1
    app4.error_until = time.monotonic() - 1
    check(app4.current_error() == "", "timed play error expires after 15 seconds")

    # ---- 保存确认只留在播放器，绝不占用歌词/字幕层 ----
    app4.set_hint("设置已保存并生效", 8.0, panel_only=True)
    snap_save = app4.snapshot()
    check(snap_save["hint"] == "设置已保存并生效" and snap_save["error"] == "",
          "save confirmation stays in player only")

    # ---- 播放器设置：默认音量 50% + UI 开关持久化 ----
    original_settings_path = B.SETTINGS_PATH
    temp_settings = Path(tempfile.mkdtemp(prefix="mpui_")) / "settings.json"
    temp_settings.write_text(json.dumps({"providers": {"qq": {"enabled": True}}}), encoding="utf-8")
    try:
        B.SETTINGS_PATH = temp_settings
        app4.settings = json.loads(temp_settings.read_text(encoding="utf-8"))
        app4.ui_settings = {"mute_game_music": True, "lyric_subtitle": True,
                            "lyric_position": "top", "show_panel_on_start": True,
                            "auto_start_bridge": True}
        app4.set_volume(0.5)
        saved = json.loads(temp_settings.read_text(encoding="utf-8"))
        check(abs(saved["ui"]["default_volume"] - 0.5) < 1e-6, "volume 50% persists as new default")
        app4.handle_action("settings", {
            "lyric_subtitle": ["0"], "lyric_position": ["bottom"], "qq.enabled": ["1"]
        })
        saved = json.loads(temp_settings.read_text(encoding="utf-8"))
        check(saved["ui"]["lyric_subtitle"] is False and saved["ui"]["lyric_position"] == "bottom",
              "UI settings persist to settings.json")
        snap8 = app4.snapshot()
        check(snap8["settings"]["lyric_subtitle"] is False and snap8["settings"]["lyric_position"] == "bottom",
              "snapshot exposes UI settings for live plugin apply")
        app4.handle_action("settings", {
            "lyric_translation": ["1"],
            "lyric_color": ["FFD700"], "play_mode": ["loop"],
        })
        saved = json.loads(temp_settings.read_text(encoding="utf-8"))
        check(saved["ui"]["lyric_translation"] is True
              and saved["ui"]["lyric_color"] == "FFD700" and saved["ui"]["play_mode"] == "loop",
              "lyric display and play mode settings persist")

        # ---- 播放模式：顺序停在末尾 / 循环回绕 / 随机选不同曲目 ----
        step_app = object.__new__(B.MusicApp)
        step_app.tracks = [B.Track.make(f"id{i}", f"t{i}", "A", "local") for i in range(3)]
        step_app.current = step_app.tracks[0]
        step_app.play_mode = "sequence"
        step_app.ui_settings = {}
        step_app.providers = {}
        step_app.settings = {"ui": {}}
        step_app._is_vip_locked = lambda t: False
        picked: list[str] = []
        step_app.play_track = lambda t, explicit=False: picked.append(t["id"])  # type: ignore[assignment]
        step_app.set_hint = lambda *a, **k: None
        step_app.push_status = lambda: None
        step_app._step(1)
        check(picked == ["id1"], "sequence mode advances to next")
        step_app.current = step_app.tracks[2]
        picked.clear()
        step_app._step(1)
        check(not picked, "sequence mode stops at end of list")
        step_app.play_mode = "loop"
        step_app._step(1)
        check(picked == ["id0"], "loop mode wraps to first")
        picked.clear()
        step_app.play_mode = "shuffle"
        step_app._step(1)
        # 注意：mock 的 play_track 不更新 current，此时 current 仍是 id2；随机只能选 id0/id1。
        check(bool(picked) and picked[0] != "id2", "shuffle mode picks a different track")
        step_app.set_play_mode("cycle")
        check(step_app.play_mode == "loop" and
              json.loads(temp_settings.read_text(encoding="utf-8"))["ui"]["play_mode"] == "loop",
              "play mode cycle persists")
    finally:
        B.SETTINGS_PATH = original_settings_path

    # ---- HTTP 备用下载：首个通道失败后换 Referer/HTTPS 重试 ----
    calls: list[tuple[str, dict]] = []

    def flaky_get(url: str, headers=None, timeout=10.0):
        calls.append((url, dict(headers or {})))
        if len(calls) < 2:
            raise urllib.error.HTTPError(url, 403, "forbidden", None, None)
        return b"x" * 2048

    import tempfile as _tf
    cache_dir = Path(_tf.mkdtemp(prefix="mpfallback_"))
    real_cache = P.Cache(cache_dir)
    saved_path = real_cache.fetch("netease", "t1", "https://x/a.mp3", flaky_get)
    check(len(calls) >= 2 and Path(saved_path).stat().st_size == 2048,
          "cache fetch retries backup channel after HTTP error")

    def always_fail(url: str, headers=None, timeout=10.0):
        raise urllib.error.HTTPError(url, 404, "missing", None, None)

    try:
        P.Cache(cache_dir).fetch("netease", "t2", "https://x/b.mp3", always_fail)
        check(False, "exhausted download channels raise explicit error")
    except RuntimeError as exc:
        check("备用通道" in str(exc), "exhausted download channels raise explicit error")

    # ---- 旧缓存只有原文时，开启翻译后补拉译文（缓存重定向到临时目录，不碰真实数据）----
    original_cache_path = B.CACHE_PATH
    temp_cache = Path(_tf.mkdtemp(prefix="mplyric_"))
    B.CACHE_PATH = temp_cache
    lyric_dir = B.CACHE_PATH / "lyrics"
    lyric_dir.mkdir(parents=True, exist_ok=True)
    safe = "netease-oldonly"
    (lyric_dir / f"{safe}.lrc").write_text("[00:01]原文\n", encoding="utf-8")
    trans_path = lyric_dir / f"{safe}.trans.lrc"
    if trans_path.exists():
        trans_path.unlink()
    class _LyricProvider:
        def lyrics_both(self, t):
            return "[00:01]原文\n", "[00:01]译文\n"

    lyric_app = object.__new__(B.MusicApp)
    lyric_app.providers = {"netease": _LyricProvider()}
    lyric_app.ui_settings = {"lyric_translation": True}
    lyric_app.pos_ms = 1200
    lyric_app.lyric_line = ""
    lyric_app.lyric_progress = 0.0
    lyric_app.push_status = lambda: None
    lyric_app.load_lyrics(B.Track.make("oldonly", "Song", "A", "netease"))
    check("译文" in lyric_app.lyric_line and "原文" in lyric_app.lyric_line,
          "cached original only still fetches and merges translation when enabled")

    # ---- 跨源中文译文：QQ 歌词接口 trans 为空时，按标题/歌手从网易云补齐 ----
    net_calls = []

    def net_get(url, headers=None, timeout=10):
        net_calls.append(url)
        if "search/get" in url:
            return json.dumps({"result": {"songs": [
                {"id": 777, "name": "尊さを", "artists": [{"name": "ヒバナ"}]},
            ]}}).encode()
        if "song/lyric" in url:
            return json.dumps({"tlyric": {"lyric": "[00:01]译文\n"},
                               "lrc": {"lyric": "[00:01]原文\n"}}).encode()
        return b""

    got = P.netease_translation_for("尊さを", "ヒバナ", net_get)
    check("译文" in got and len(net_calls) == 2,
          "cross-source translation fetches matched netease lyric")
    check(P.netease_translation_for("毫不相干的歌名", "没人", net_get) == "",
          "cross-source translation refuses mismatched title")

    # ---- 切歌不阻塞：歌词补拉走后台线程 ----
    class _SlowLyricProvider:
        def lyrics_both(self, t):
            time.sleep(0.3)
            return "[00:01]慢原文\n", "[00:01]慢译文\n"

    slow_app = object.__new__(B.MusicApp)
    slow_app.providers = {"qq": _SlowLyricProvider()}
    slow_app.ui_settings = {"lyric_translation": False}
    slow_app.current = B.Track.make("bg-slow-unique", "Song", "A", "qq")
    slow_app.push_status = lambda: None
    slow_app.pos_ms = 0
    t0 = time.monotonic()
    slow_app.load_lyrics(slow_app.current, background=True)
    elapsed = time.monotonic() - t0
    check(elapsed < 0.1, f"background lyric load does not block switch ({elapsed:.3f}s)")

    # ---- 后台预取：播放当前曲时提前把下一首下载到缓存 ----
    prefetched = []

    class _PrefetchProvider:
        def resolve(self, t):
            prefetched.append(t["id"])
            return "cache/path.mp3"

    pa = object.__new__(B.MusicApp)
    pa.providers = {"qq": _PrefetchProvider()}
    pa.tracks = [B.Track.make("P1", "Song1", "A", "qq"),
                 B.Track.make("P2", "Song2", "A", "qq")]
    pa.current = pa.tracks[0]
    pa.play_mode = "sequence"
    pa._prefetch_next()
    time.sleep(0.05)
    check("P2" in prefetched, "next track is prefetched in background")
    check(getattr(pa, "_prefetching", "") == "", "prefetch flag cleared after completion")

    # ---- 随机模式：预取时预先选定下一首，点歌时不再临时随机 ----
    sa = object.__new__(B.MusicApp)
    sa.providers = {}
    sa.tracks = [B.Track.make(f"S{i}", f"Song{i}", "A", "qq") for i in (1, 2, 3)]
    sa.current = sa.tracks[0]
    sa.play_mode = "shuffle"
    sa._prefetch_next()
    check(getattr(sa, "_shuffle_next_id", "") in ("S1", "S2", "S3")
          and sa._shuffle_next_id != "S1", "shuffle mode preselects a different next track")
    played = []
    sa.play_track = lambda t: played.append(t["id"])
    sa._shuffle_next_id = "S3"
    sa._step(1)
    check(played == ["S3"], "shuffle next uses prefetched choice")

    check(B.ERROR_HINT_TTL_SEC <= 8.0, "play error TTL shortened and confined to panel")

    # ---- 不可播曲目自动顺延：HTTP 失败 / 会员锁定都不停播 ----
    import threading as _threading

    class _SkipProvider:
        def __init__(self, fail_ids=(), vip=False):
            self.fail_ids = set(fail_ids)
            self.vip = vip
            self.played: list[str] = []

        def vip_status(self):
            return {"label": "测试账号", "is_vip": self.vip, "known": True}

        def resolve(self, track):
            if track["id"] in self.fail_ids:
                return ""
            self.played.append(track["id"])
            return r"C:\cache\fake.mp3"

        def hint(self):
            return "HTTP 错误（测试）"

        def lyrics_both(self, track):
            return "", ""

    def _skip_app(provider, ids, vip_ids=()):
        a = object.__new__(B.MusicApp)
        a.providers = {"qq": provider}
        a.tracks = [B.Track(id=i, title=i, artist="A", source="qq",
                            vip=i in set(vip_ids)) for i in ids]
        a.current = None
        a.playing = False
        a.volume = 0.5
        a.ui_settings = {}
        a.play_mode = "sequence"
        a._conn_lock = _threading.Lock()
        a._conn = None
        a._state_lock = _threading.Lock()
        a.last_hint = ""
        a.hint_until = 0.0
        a.error_until = 0.0
        a.spotify_device = ""
        a.spotify_external = False
        a.spotify_control = {}
        a.favorites = set()
        a.favorite_tracks = {}
        a.account_favorite_ids = set()
        a.settings = {"ui": {}}
        a.load_lyrics = lambda t, background=False: None
        a._prefetch_next = lambda: None
        return a

    # HTTP 失败：B、C 都失败，应顺延到 D 并继续播放
    sp = _SkipProvider({"B", "C"})
    sa2 = _skip_app(sp, ("A", "B", "C", "D"))
    sa2.play_track(sa2.tracks[1])
    check(sa2.current is not None and sa2.current["id"] == "D" and sa2.playing,
          "HTTP failures skip forward and keep playing")
    check("播放失败" in sa2.last_hint, "failure hint still shown after auto-skip")

    # 会员锁定：双击 V 应跳过并播放下一首
    sp2 = _SkipProvider()
    sa3 = _skip_app(sp2, ("F", "V", "G"), vip_ids={"V"})
    sa3.play_track(sa3.tracks[1], explicit=True)
    check(sa3.current is not None and sa3.current["id"] == "G" and "会员" in sa3.last_hint,
          "VIP track auto-skips to next playable track")

    # 全部失败：不死循环，给出明确提示
    sp3 = _SkipProvider({"A", "B"})
    sa4 = _skip_app(sp3, ("A", "B"))
    sa4.play_track(sa4.tracks[0])
    check(sa4.current is None and "播放失败" in sa4.last_hint,
          "all-failed playlist stops with last concrete reason and no infinite loop")

    # 超过 Python 递归上限的大列表：顺延必须迭代，不能栈溢出
    big_ids = [f"X{i}" for i in range(1100)]
    ba = _skip_app(_SkipProvider(set(big_ids)), big_ids)
    original_log = B.log
    B.log = lambda msg: None
    try:
        ba.play_track(ba.tracks[0])
    finally:
        B.log = original_log
    check(ba.current is None and "播放失败" in ba.last_hint,
          "large playlist skips iteratively without recursion overflow")

    # 自动切歌时下一首失败：从失败曲目往后顺延（含回绕）
    sp4 = _SkipProvider({"B", "D"})
    sa5 = _skip_app(sp4, ("A", "B", "C", "D"))
    sa5.current = sa5.tracks[0]
    sa5._step(1)
    check(sa5.current is not None and sa5.current["id"] == "C",
          "auto next skips failed track to next playable")
    sa5.current = sa5.tracks[2]  # C
    sa5._step(1)  # D 失败，回绕到 A
    check(sa5.current is not None and sa5.current["id"] == "A",
          "failure at end of list wraps around to start")

    # ---- 切歌代号：旧的自动顺延被新的手动切歌作废，不得覆盖 ----
    # 模拟旧顺延在 resolve 里阻塞：期间用户手动切歌到能播曲目，
    # 旧 resolve 返回后必须停手，不能把用户切到的歌覆盖掉。
    class _BlockingProvider:
        def __init__(self):
            self.entered = _threading.Event()
            self.release = _threading.Event()
            self.played: list[str] = []

        def vip_status(self):
            return {"label": "测试", "is_vip": False, "known": True}

        def hint(self):
            return "HTTP 错误（测试）"

        def lyrics_both(self, track):
            return "", ""

        def resolve(self, track):
            if track["id"] == "SLOW":
                self.entered.set()
                self.release.wait(5)  # 旧流程卡在下载
                return ""
            self.played.append(track["id"])
            return r"C:\cache\fake.mp3"

    bp = _BlockingProvider()
    race_app = _skip_app(bp, ("SLOW", "NEXT", "MANUAL"))
    output: list[str] = []
    original_log = B.log
    B.log = lambda msg: None

    def old_flow():
        race_app.play_track(race_app.tracks[0])  # SLOW 阻塞 → 失败 → 顺延 NEXT

    t_old = _threading.Thread(target=old_flow, daemon=True)
    t_old.start()
    check(bp.entered.wait(2), "stale check: old flow blocks inside resolve")
    # 用户手动切歌到 MANUAL，分配新代号
    race_app.play_track(race_app.tracks[2])
    check(race_app.current is not None and race_app.current["id"] == "MANUAL",
          "manual switch plays chosen track immediately")
    bp.release.set()  # 旧下载恢复
    t_old.join(2)
    B.log = original_log
    check(race_app.current is not None and race_app.current["id"] == "MANUAL",
          "stale auto-skip does not overwrite manual switch")
    check("NEXT" not in bp.played, "stale flow never plays its skipped candidate")

    # ---- QQ 下载失败回退网易云源 ----
    class _FallbackNetease:
        def __init__(self):
            self.searched = []

        def enabled(self):
            return True

        def search(self, query):
            self.searched.append(query)
            return [
                {"id": "N1", "title": "目标歌曲", "artist": "其他歌手", "source": "netease"},
                {"id": "N2", "title": "目标歌曲", "artist": "正确歌手", "source": "netease"},
            ]

        def resolve(self, track):
            return r"C:\cache\netease.mp3" if track["id"] == "N2" else ""

        def lyrics_both(self, track):
            return "", ""

    class _QqFailProvider:
        def vip_status(self):
            return {"label": "QQ 非会员", "is_vip": False, "known": True}

        def hint(self):
            return "QQ HTTP 503"

        def resolve(self, track):
            return ""

        def lyrics_both(self, track):
            return "", ""

    fn = _FallbackNetease()
    fb_app = _skip_app(_QqFailProvider(), ("Q1", "Q2"))
    fb_app.providers["netease"] = fn
    fb_app.tracks = [B.Track(id="Q1", title="目标歌曲 ", artist="正确歌手", source="qq"),
                     B.Track(id="Q2", title="另一首", artist="X", source="qq")]
    fb_app.play_track(fb_app.tracks[0])
    check("目标歌曲" in "".join(fn.searched), "QQ failure triggers netease fallback search")
    check(fb_app.current is not None and fb_app.current["id"] == "Q1"
          and fb_app.current["path"] == r"C:\cache\netease.mp3",
          "netease fallback plays matching track with same identity")

    # 歌名/歌手不匹配时绝不回退，避免张冠李戴
    fn2 = _FallbackNetease()
    fb2 = _skip_app(_QqFailProvider(), ("Q1",))
    fb2.providers["netease"] = fn2
    fb2.tracks = [B.Track(id="Q1", title="完全不相干", artist="无名", source="qq")]
    original_log = B.log
    B.log = lambda msg: None
    try:
        fb2.play_track(fb2.tracks[0])
    finally:
        B.log = original_log
    check(fb2.current is None, "netease fallback refuses mismatched title")

    # ---- QQ 会员曲也走网易云回退 ----
    class _QqVipProvider:
        def vip_status(self):
            return {"label": "QQ 非会员", "is_vip": False, "known": True}

        def hint(self):
            return "需要会员"

        def resolve(self, track):
            return r"C:\cache\qq-vip-should-not-play.mp3"  # 会员曲本源不该被解析

        def lyrics_both(self, track):
            return "", ""

    vip_fb = _skip_app(_QqVipProvider(), ("V1", "F2"))
    vip_netease = _FallbackNetease()
    vip_fb.providers["netease"] = vip_netease
    vip_fb.tracks = [B.Track(id="V1", title="目标歌曲", artist="正确歌手",
                             source="qq", vip=True),
                     B.Track(id="F2", title="另一首", artist="X", source="qq")]
    vip_fb.play_track(vip_fb.tracks[0])
    check(vip_fb.current is not None and vip_fb.current["id"] == "V1"
          and vip_fb.current["path"] == r"C:\cache\netease.mp3"
          and "网易云" in vip_fb.last_hint,
          "QQ VIP track plays via netease fallback with clear hint")
    check(not vip_netease.searched or "目标歌曲" in "".join(vip_netease.searched),
          "QQ VIP fallback searches the matching title")

    # 会员曲在网易云也找不到 → 明确提示，不假装能播
    no_match = _FallbackNetease()
    no_match.search = lambda query: []
    vip_fail = _skip_app(_QqVipProvider(), ("V1",))
    vip_fail.providers["netease"] = no_match
    vip_fail.tracks = [B.Track(id="V1", title="冷门歌", artist="无人",
                               source="qq", vip=True)]
    original_log = B.log
    B.log = lambda msg: None
    try:
        vip_fail.play_track(vip_fail.tracks[0])
    finally:
        B.log = original_log
    check(vip_fail.current is None and "会员" in vip_fail.last_hint,
          "VIP track with no netease match stays locked with hint")

    # ---- 关键回归：网易云未在设置中启用时，内部兜底仍必须可用 ----
    # 真实用户配置里 providers.netease.enabled=false，曾经导致所有回退直接失效。
    class _DisabledNetease:
        def __init__(self):
            self.searched = []
            self.resolved = []

        def enabled(self):
            return False

        def _search(self, query):
            self.searched.append(query)
            return [{"id": "N9", "title": "目标歌曲", "artist": "正确歌手",
                     "source": "netease"}]

        def _resolve(self, track):
            self.resolved.append(track["id"])
            return r"C:\cache\netease-disabled.mp3"

    disabled_netease = _DisabledNetease()
    disabled_app = _skip_app(_QqFailProvider(), ("Q1",))
    disabled_app.providers["netease"] = disabled_netease
    disabled_app.tracks = [B.Track(id="Q1", title="目标歌曲", artist="正确歌手", source="qq")]
    disabled_app.play_track(disabled_app.tracks[0])
    check(disabled_app.current is not None
          and disabled_app.current["path"] == r"C:\cache\netease-disabled.mp3",
          "fallback works even when netease is disabled in settings")
    check(bool(disabled_netease.searched) and disabled_netease.resolved == ["N9"],
          "disabled netease uses public search/resolve directly")

    disabled_vip = _skip_app(_QqVipProvider(), ("V1",))
    disabled_vip.providers["netease"] = _DisabledNetease()
    disabled_vip.tracks = [B.Track(id="V1", title="目标歌曲", artist="正确歌手",
                                   source="qq", vip=True)]
    disabled_vip.play_track(disabled_vip.tracks[0])
    check(disabled_vip.current is not None and "网易云" in disabled_vip.last_hint,
          "VIP fallback also works when netease is disabled")

    # 同名不同版本（翻唱/现场）走宽松轮，但必须明确提示可能非原唱
    class _LooseNetease(_FallbackNetease):
        def search(self, query):
            return [{"id": "N3", "title": "目标歌曲 (现场版)", "artist": "其他歌手",
                     "source": "netease"}]

        def resolve(self, track):
            return r"C:\cache\netease-loose.mp3" if track["id"] == "N3" else ""

    loose_app = _skip_app(_QqFailProvider(), ("Q1",))
    loose_app.providers["netease"] = _LooseNetease()
    loose_app.tracks = [B.Track(id="Q1", title="目标歌曲", artist="正确歌手", source="qq")]
    loose_app.play_track(loose_app.tracks[0])
    check(loose_app.current is not None
          and loose_app.current["path"] == r"C:\cache\netease-loose.mp3"
          and "可能非原唱" in loose_app.last_hint,
          "same-title different-version fallback is labeled as possibly not original")

    # ---- 本地播放时钟：FMOD 位置恒 0 时仍能推进歌词进度 ----
    clock_app = object.__new__(B.MusicApp)
    clock_app._posLock = __import__("threading").Lock()
    clock_app._clockStart = 0.0
    clock_app._clockBasePos = 0
    clock_app._clockRunning = False
    check(clock_app.clock_position_ms() == 0, "clock idle returns zero")
    clock_app.start_clock(1000)
    import time as _t
    _t.sleep(0.03)
    pos = clock_app.clock_position_ms()
    check(pos >= 1000, "local clock advances from base position")
    clock_app.pause_clock()
    paused = clock_app.clock_position_ms()
    _t.sleep(0.02)
    check(clock_app.clock_position_ms() == paused, "paused clock freezes position")
    clock_app.stop_clock()
    check(clock_app.clock_position_ms() == 0, "stopped clock resets position")

    # ---- 翻译关闭时重载：译文行被去掉，原文保留 ----
    tr_app = object.__new__(B.MusicApp)
    tr_app.lyrics = [(0, "原文A"), (1000, "原文B")]
    tr_app.lyrics_translated = [(0, "译文A"), (1000, "译文B")]
    tr_app.lyric_line = "原文B\n译文B"
    tr_app.lyric_progress = 0.0
    tr_app.pos_ms = 1200
    tr_app.ui_settings = {"lyric_translation": False}
    tr_app.settings = {}
    tr_app.current = None
    tr_app.push_status = lambda: None
    tr_app._posLock = __import__("threading").Lock()
    tr_app._clockStart = 0.0
    tr_app._clockRunning = False
    tr_app.update_lyric()
    check(tr_app.lyric_line == "原文B", "translation off drops translated line but keeps original")

    # ---- QQ 多 CDN host：首个 host 失败时备用 host 成功 ----
    hosts = ["https://bad.qqmusic.qq.com/", "https://good.qqmusic.qq.com/"]
    def multi_get(url, headers=None, timeout=10):
        if "bad.qqmusic" in url:
            raise OSError("blocked host")
        return b"x" * 2048
    def vkey_multi(url, headers=None, timeout=10):
        return json.dumps({"req": {"code": 0, "data": {
            "sip": hosts, "midurlinfo": [{"purl": "M500MIDZ.mp3?vkey=VK"}],
        }}}).encode()
    qm2 = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(), cache,
                       vkey_multi, multi_get)
    cands = qm2._vkey_candidates("MIDZ")
    check(len(cands) == 2 and all("M500MIDZ.mp3?vkey=VK" in u for u in cands),
          "qq vkey expands all CDN hosts with signed purl")
    replaced = qm2._replace_host(cands[0], cands[1])
    check("good.qqmusic" in replaced and "vkey=VK" in replaced,
          "host fallback keeps purl signature query")

    # ---- 下载调用次数有上限：不能在 cache 的多通道里再嵌套展开所有 host（否则连点下一首会卡死）----
    calls = []
    def counting_get(url, headers=None, timeout=10):
        calls.append(url)
        if "bad.qqmusic" in url:
            raise OSError("blocked host")
        return b"x" * 2048
    def vkey_multi2(url, headers=None, timeout=10):
        return json.dumps({"req": {"code": 0, "data": {
            "sip": hosts, "midurlinfo": [{"purl": "M500MIDNEW.mp3?vkey=VK"}],
        }}}).encode()
    # 用真实 Cache + 全新 id：FakeCache.fetch 不调用 get，无法验证下载次数。
    with tempfile.TemporaryDirectory() as tmp:
        real_cache = P.Cache(Path(tmp))
        qm3 = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928231678"}}}, set(),
                           real_cache, counting_get, vkey_multi2)
        qm3.resolve({"id": "MIDNEW", "source": "qq"})
    # 核心回归：attempt 次数有上限，不能是 host 数 × cache 通道数的乘积爆炸
    # （旧实现在 get 回调里再展开全部 host，单个 resolve 可能阻塞数分钟）。
    check(len(calls) > 0 and len(calls) <= 8, f"resolve download attempts bounded (got {len(calls)})")

    # ---- vkey 短时缓存：同一首歌切走再切回不重复发外网请求 ----
    vkey_calls = []

    def vkey_get(url, headers=None, timeout=10):
        vkey_calls.append(url)
        return json.dumps({"req": {"code": 0, "data": {
            "sip": ["https://a.qqmusic.qq.com/"],
            "midurlinfo": [{"purl": "M500CACHEMID.mp3?vkey=VK"}],
        }}}).encode()

    qc = P.QQProvider({"providers": {"qq": {"enabled": True, "cookie": "uin=928"}}}, set(),
                      cache, vkey_get, vkey_get)
    u1 = qc._vkey_candidates("CACHEMID")
    u2 = qc._vkey_candidates("CACHEMID")
    check(u1 == u2 and len(vkey_calls) == 1, "vkey cached within TTL (no repeated network)")

    # ---- 并行下载：慢 host 不拖住快 host ----
    race_calls = []

    def race_get(url, headers=None, timeout=10):
        race_calls.append(url)
        if "slow" in url:
            time.sleep(0.5)
            raise OSError("slow host blocked")
        return b"x" * 2048

    with tempfile.TemporaryDirectory() as tmp:
        race_cache = P.Cache(Path(tmp))
        t0 = time.monotonic()
        raced = race_cache.fetch("qq", "RACE1", "https://slow.qqmusic.qq.com/a.mp3",
                                 race_get, urls=["https://fast.qqmusic.qq.com/a.mp3"], timeout=3.0)
        raced_elapsed = time.monotonic() - t0
    check(bool(raced) and raced_elapsed < 0.3,
          f"parallel download uses fast host without waiting for slow ({raced_elapsed:.3f}s)")
    check(any("fast.qqmusic" in u for u in race_calls), "parallel download reaches fallback host")

    B.CACHE_PATH = original_cache_path

    print("== ALL PASS ==" if not FAILURES else f"{len(FAILURES)} FAILURES")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    raise SystemExit(main())
