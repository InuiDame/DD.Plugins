#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Spotify 授权助手离线单测：不发真实请求、不打开浏览器。"""
from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import time
import urllib.parse
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spotify_auth as S  # noqa: E402

FAILURES: list[str] = []


def check(condition: bool, name: str) -> None:
    if condition:
        print("PASS:", name)
    else:
        FAILURES.append(name)
        print("FAIL:", name)


def main() -> int:
    verifier, challenge = S.pkce_pair()
    expected = hashlib.sha256(verifier.encode()).digest()
    import base64
    expected_challenge = base64.urlsafe_b64encode(expected).rstrip(b"=").decode()
    check(challenge == expected_challenge, "pkce challenge is S256 of verifier")
    check("=" not in verifier and "=" not in challenge, "pkce values are unpadded urlsafe base64")

    url = S.build_authorize_url("cid", S.DEFAULT_REDIRECT, "st", challenge)
    query = urllib.parse.parse_qs(urllib.parse.urlparse(url).query)
    check(query["client_id"] == ["cid"] and query["state"] == ["st"], "authorize url carries client/state")
    check(query["code_challenge_method"] == ["S256"] and "streaming" in query["scope"][0], "authorize url uses PKCE + streaming scope")

    root = Path(tempfile.mkdtemp(prefix="mpspotify_"))
    settings = root / "settings.json"
    settings.write_text(json.dumps({"providers": {"spotify": {"enabled": False, "client_id": ""}}}), encoding="utf-8")
    opened: list[str] = []
    calls: list[dict[str, str]] = []

    def post(url, data, headers=None, timeout=10):
        calls.append(data)
        if data.get("grant_type") == "authorization_code":
            return b'{"access_token":"A1","refresh_token":"R1","expires_in":3600}'
        return b'{"access_token":"A2","expires_in":3600}'

    auth = S.SpotifyAuth(settings, lambda _: None, post, lambda url: opened.append(url) or True)
    ok, message = auth.begin()
    check(not ok and "client_id" in message, "begin without client_id gives explicit hint")

    data = json.loads(settings.read_text(encoding="utf-8"))
    data["providers"]["spotify"]["client_id"] = "cid"
    settings.write_text(json.dumps(data), encoding="utf-8")
    ok, _ = auth.begin()
    check(ok and len(opened) == 1 and "code_challenge=" in opened[0], "begin opens authorize URL")
    state = urllib.parse.parse_qs(urllib.parse.urlparse(opened[0]).query)["state"][0]

    check(not auth.callback("CODE", "wrong")[0], "callback rejects unknown state")
    second_verifier = auth._pending[state][0]
    ok, message = auth.callback("CODE", state)
    check(ok and calls[-1]["code_verifier"] == second_verifier, "callback exchanges code with PKCE verifier")
    saved = json.loads(settings.read_text(encoding="utf-8"))["providers"]["spotify"]
    check(saved["access_token"] == "A1" and saved["refresh_token"] == "R1", "callback saves tokens")
    check(saved["enabled"] is True, "callback enables spotify provider")

    saved["token_expires_at"] = time.time() - 10
    settings.write_text(json.dumps({"providers": {"spotify": saved}}), encoding="utf-8")
    check(auth.access_token() == "A2" and calls[-1]["grant_type"] == "refresh_token", "expired token is refreshed")

    print("== ALL PASS ==" if not FAILURES else f"{len(FAILURES)} FAILURES")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    raise SystemExit(main())
