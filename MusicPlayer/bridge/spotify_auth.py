#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Spotify Web Playback SDK 的本地授权助手（PKCE，无 client_secret）。

适用范围：个人、非商业的本地 mod。Spotify 官方文档允许非商业使用 Web Playback SDK，
但要求：用户自己的 Premium 账号、在 Dashboard 注册应用取得 client_id、用户走 OAuth 授权。
本模块不替代商业授权；不绕过 DRM；音频由浏览器内的官方 SDK 播放。
"""

from __future__ import annotations

import base64
import hashlib
import json
import os
import time
import urllib.parse
import webbrowser
from pathlib import Path
from typing import Any, Callable

from providers import http_post

AUTHORIZE_URL = "https://accounts.spotify.com/authorize"
TOKEN_URL = "https://accounts.spotify.com/api/token"
DEFAULT_REDIRECT = "http://127.0.0.1:17322/api/spotify/callback"
SCOPES = "user-read-playback-state user-modify-playback-state streaming user-read-email"


def pkce_pair() -> tuple[str, str]:
    verifier = base64.urlsafe_b64encode(os.urandom(32)).rstrip(b"=").decode("ascii")
    challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode("ascii")).digest()).rstrip(b"=").decode("ascii")
    return verifier, challenge


def build_authorize_url(client_id: str, redirect_uri: str, state: str, challenge: str) -> str:
    query = urllib.parse.urlencode({
        "client_id": client_id,
        "response_type": "code",
        "redirect_uri": redirect_uri,
        "state": state,
        "scope": SCOPES,
        "code_challenge_method": "S256",
        "code_challenge": challenge,
    })
    return f"{AUTHORIZE_URL}?{query}"


def parse_token(payload: bytes) -> dict[str, Any]:
    text = payload.decode("utf-8", "replace").strip()
    if not text.startswith("{"):
        return {}
    try:
        value = json.loads(text)
    except json.JSONDecodeError:
        return {}
    return value if isinstance(value, dict) else {}


class SpotifyAuth:
    def __init__(
        self,
        settings_path: Path,
        logger: Callable[[str], None],
        post: Callable[..., bytes] = http_post,
        open_browser: Callable[[str], bool] = webbrowser.open,
    ) -> None:
        self.settings_path = settings_path
        self.log = logger
        self._post = post
        self._open_browser = open_browser
        self._pending: dict[str, tuple[str, float]] = {}
        self._last_error = ""

    def _settings(self) -> dict[str, Any]:
        try:
            return json.loads(self.settings_path.read_text(encoding="utf-8"))
        except Exception:  # noqa: BLE001 - 配置损坏时重建最小结构
            return {"providers": {}}

    def _save(self, settings: dict[str, Any]) -> None:
        self.settings_path.write_text(json.dumps(settings, ensure_ascii=False, indent=2), encoding="utf-8")

    def _spotify(self, settings: dict[str, Any] | None = None) -> dict[str, Any]:
        node = (settings or self._settings()).get("providers", {}).get("spotify", {})
        return node if isinstance(node, dict) else {}

    def pending_count(self) -> int:
        now = time.time()
        self._pending = {key: value for key, value in self._pending.items() if value[1] > now}
        return len(self._pending)

    def status(self) -> dict[str, Any]:
        node = self._spotify()
        return {
            "client_configured": bool(node.get("client_id")),
            "token": bool(node.get("access_token")),
            "refresh_token": bool(node.get("refresh_token")),
            "expires_at": float(node.get("token_expires_at") or 0),
            "error": self._last_error,
        }

    def begin(self) -> tuple[bool, str]:
        node = self._spotify()
        client_id = str(node.get("client_id", "")).strip()
        if not client_id:
            self._last_error = "未配置 Spotify client_id：在设置里填入后重试"
            return False, self._last_error
        redirect = str(node.get("redirect_uri") or DEFAULT_REDIRECT).strip()
        verifier, challenge = pkce_pair()
        state = base64.urlsafe_b64encode(os.urandom(16)).rstrip(b"=").decode("ascii")
        self._pending[state] = (verifier, time.time() + 600)
        url = build_authorize_url(client_id, redirect, state, challenge)
        try:
            self._open_browser(url)
        except Exception as exc:  # noqa: BLE001
            self._last_error = f"无法打开浏览器: {exc}"
            return False, self._last_error
        self._last_error = ""
        self.log("Spotify 授权页面已打开")
        return True, "已打开 Spotify 授权页面，登录完成后自动回调"

    def callback(self, code: str, state: str) -> tuple[bool, str]:
        pending = self._pending.pop(state, None)
        if not pending:
            self._last_error = "授权 state 不匹配或已过期，请重新登录"
            return False, self._last_error
        verifier, expires = pending
        if time.time() > expires:
            self._last_error = "授权请求已过期，请重新登录"
            return False, self._last_error
        if not code:
            self._last_error = "Spotify 未返回授权码"
            return False, self._last_error

        node = self._spotify()
        redirect = str(node.get("redirect_uri") or DEFAULT_REDIRECT).strip()
        payload = self._post(TOKEN_URL, {
            "grant_type": "authorization_code",
            "code": code,
            "redirect_uri": redirect,
            "client_id": str(node.get("client_id", "")).strip(),
            "code_verifier": verifier,
        })
        token = parse_token(payload)
        access = str(token.get("access_token", ""))
        if not access:
            self._last_error = f"换取 Spotify token 失败: {token.get('error', 'unknown')}"
            return False, self._last_error
        self._store_tokens(access, str(token.get("refresh_token") or ""), token.get("expires_in"))
        return True, "Spotify 授权完成"

    def access_token(self) -> str:
        node = self._spotify()
        token = str(node.get("access_token", ""))
        expiry = float(node.get("token_expires_at") or 0)
        if token and time.time() < expiry - 30:
            return token
        refresh = str(node.get("refresh_token", ""))
        if not refresh:
            return token if time.time() < expiry else ""
        client_id = str(node.get("client_id", "")).strip()
        if not client_id:
            return ""
        payload = self._post(TOKEN_URL, {
            "grant_type": "refresh_token",
            "refresh_token": refresh,
            "client_id": client_id,
        })
        token_data = parse_token(payload)
        access = str(token_data.get("access_token", ""))
        if not access:
            self._last_error = "Spotify token 刷新失败，请重新登录"
            return ""
        self._store_tokens(access, str(token_data.get("refresh_token") or refresh), token_data.get("expires_in"))
        return access

    def _store_tokens(self, access: str, refresh: str, expires_in: Any) -> None:
        settings = self._settings()
        node = settings.setdefault("providers", {}).setdefault("spotify", {})
        node["access_token"] = access
        if refresh:
            node["refresh_token"] = refresh
        try:
            seconds = float(expires_in)
        except (TypeError, ValueError):
            seconds = 3600.0
        node["token_expires_at"] = time.time() + seconds
        node["enabled"] = True
        self._save(settings)
        self.log("Spotify token 已保存")
