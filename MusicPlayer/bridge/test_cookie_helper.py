#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""登录助手离线单测：不发网络请求、不启动浏览器。"""
from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cookie_helper as C  # noqa: E402

FAILURES: list[str] = []


def check(condition: bool, name: str) -> None:
    if condition:
        print("PASS:", name)
    else:
        FAILURES.append(name)
        print("FAIL:", name)


def main() -> int:
    cookies = [
        {"name": "MUSIC_U", "value": "u1", "domain": "music.163.com"},
        {"name": "__csrf", "value": "c1", "domain": ".163.com"},
        {"name": "unrelated", "value": "x", "domain": "example.com"},
        {"name": "MUSIC_U", "value": "dup", "domain": "163.com"},
    ]
    header = C.cookies_to_header(cookies, "netease")
    check(header == "MUSIC_U=u1; __csrf=c1", "netease cookie header filters other domains and dedups")
    check(C.has_login_cookie(header, "netease"), "netease login marker detected")

    qq_cookies = [
        {"name": "uin", "value": "123", "domain": "y.qq.com"},
        {"name": "skey", "value": "s1", "domain": ".qq.com"},
        {"name": "foreign", "value": "x", "domain": "other.org"},
    ]
    qq_header = C.cookies_to_header(qq_cookies, "qq")
    check(qq_header == "uin=123; skey=s1", "qq cookie header keeps y.qq.com family")
    check(C.has_login_cookie(qq_header, "qq"), "qq login marker detected")
    check(not C.has_login_cookie("uin=1", "qq"), "guest cookie is not treated as logged in")

    root = Path(tempfile.mkdtemp(prefix="mplogin_"))
    settings = root / "settings.json"
    settings.write_text(json.dumps({"providers": {"netease": {"enabled": False, "cookie": ""}}}), encoding="utf-8")
    manager = C.LoginManager(settings, root / "profiles", logger=lambda _: None)
    manager._save_cookie("netease", "MUSIC_U=u1")
    saved = json.loads(settings.read_text(encoding="utf-8"))
    check(saved["providers"]["netease"]["cookie"] == "MUSIC_U=u1", "cookie saved to settings.json")
    check(saved["providers"]["netease"]["enabled"] is True, "platform enabled after login")
    check(not manager.start("unknown"), "unknown platform rejected")
    snapshot = manager.snapshot()
    check(len(snapshot) == 2 and all("state" in item for item in snapshot), "login snapshot exposes both platforms")

    print("== ALL PASS ==" if not FAILURES else f"{len(FAILURES)} FAILURES")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    raise SystemExit(main())
