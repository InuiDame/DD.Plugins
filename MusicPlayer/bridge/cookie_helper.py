#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一次性登录助手：自动取得网易云 / QQ 音乐在本机登录后生成的 cookie。

边界（重要）：
  - 不读取、不解密用户现有浏览器的 cookie 数据库。
  - 用**独立的用户配置目录**启动一个浏览器实例，用户在该窗口里正常登录；
    随后通过本地 DevTools 协议读取这个独立配置里的 cookie。
  - cookie 只写入本机 bridge/settings.json，不上传、不发给第三方。
  - 只保留该平台域名下的 cookie，并把浏览器进程关掉。

因此这不是"绕过登录"，而是把用户自己的登录动作自动化为一次弹窗。
"""

from __future__ import annotations

import base64
import json
import os
import socket
import struct
import subprocess
import threading
import time
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any, Callable

DEBUG_PORT = 17323

PLATFORMS: dict[str, dict[str, Any]] = {
    "netease": {
        "login_url": "https://music.163.com/",
        "cookie_urls": ["https://music.163.com/"],
        "domains": ("music.163.com", ".163.com", "163.com"),
        "required_any": ("MUSIC_U", "MUSIC_A", "__csrf"),
        "label": "网易云音乐",
    },
    "qq": {
        "login_url": "https://y.qq.com/",
        "cookie_urls": ["https://y.qq.com/", "https://u.y.qq.com/"],
        "domains": ("y.qq.com", ".y.qq.com", "qq.com", ".qq.com"),
        "required_any": ("skey", "p_skey", "qqmusic_key"),
        "label": "QQ 音乐",
    },
}

BROWSER_CANDIDATES = (
    r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Microsoft\Edge\Application\msedge.exe",
    r"C:\Program Files\Google\Chrome\Application\chrome.exe",
    r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe",
)


def log(message: str) -> None:
    print(f"[login] {message}", flush=True)


def find_browser() -> str:
    for path in BROWSER_CANDIDATES:
        if Path(path).is_file():
            return path
    return ""


def _domain_matches(domain: str, allowed: tuple[str, ...]) -> bool:
    domain = domain.lstrip(".").lower()
    return any(domain == item.lstrip(".").lower() or domain.endswith("." + item.lstrip(".").lower()) for item in allowed)


def cookies_to_header(cookies: list[dict[str, Any]], platform: str) -> str:
    """过滤到目标平台域名，并拼成 requests 风格的 Cookie 头。"""
    config = PLATFORMS[platform]
    pairs: list[str] = []
    seen: set[str] = set()
    for cookie in cookies:
        name = str(cookie.get("name", ""))
        value = str(cookie.get("value", ""))
        domain = str(cookie.get("domain", ""))
        if not name or not value or name in seen:
            continue
        if not _domain_matches(domain, config["domains"]):
            continue
        seen.add(name)
        pairs.append(f"{name}={value}")
    return "; ".join(pairs)


def has_login_cookie(header: str, platform: str) -> bool:
    names = {part.strip().split("=", 1)[0] for part in header.split(";") if "=" in part}
    return any(key in names for key in PLATFORMS[platform]["required_any"])


class _WebSocket:
    """最小 RFC6455 客户端：CDP 只需要文本帧，不需要第三方库。"""

    def __init__(self, url: str, timeout: float = 5.0) -> None:
        parsed = urllib.parse.urlparse(url)
        self.sock = socket.create_connection((parsed.hostname, parsed.port or 80), timeout=timeout)
        self.sock.settimeout(timeout)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        path = parsed.path + (("?" + parsed.query) if parsed.query else "")
        request = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {parsed.hostname}:{parsed.port or 80}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(request.encode("ascii"))
        response = bytearray()
        while b"\r\n\r\n" not in response:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("DevTools WebSocket 握手被关闭")
            response.extend(chunk)
        if b" 101 " not in response.split(b"\r\n", 1)[0]:
            raise RuntimeError("DevTools WebSocket 握手失败")

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def _read_exact(self, size: int) -> bytes:
        data = bytearray()
        while len(data) < size:
            chunk = self.sock.recv(size - len(data))
            if not chunk:
                raise RuntimeError("DevTools WebSocket 连接中断")
            data.extend(chunk)
        return bytes(data)

    def send(self, text: str) -> None:
        payload = text.encode("utf-8")
        mask = os.urandom(4)
        length = len(payload)
        if length < 126:
            header = bytes((0x81, 0x80 | length))
        elif length < 65536:
            header = bytes((0x81, 0x80 | 126)) + struct.pack("!H", length)
        else:
            header = bytes((0x81, 0x80 | 127)) + struct.pack("!Q", length)
        masked = bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload))
        self.sock.sendall(header + mask + masked)

    def receive(self) -> str:
        while True:
            first, second = self._read_exact(2)
            opcode = first & 0x0F
            masked = bool(second & 0x80)
            length = second & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._read_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._read_exact(8))[0]
            mask = self._read_exact(4) if masked else b""
            payload = self._read_exact(length)
            if mask:
                payload = bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload))
            if opcode == 0x9:  # ping -> pong
                self.sock.sendall(bytes((0x8A, 0x80)) + b"\x00\x00\x00\x00")
                continue
            if opcode in (0x1, 0x2):
                return payload.decode("utf-8", "replace")
            if opcode == 0x8:
                raise RuntimeError("DevTools WebSocket 已关闭")


class LoginManager:
    def __init__(
        self,
        settings_path: Path,
        profile_root: Path,
        logger: Callable[[str], None] = log,
    ) -> None:
        self.settings_path = settings_path
        self.profile_root = profile_root
        self.log = logger
        self.states: dict[str, dict[str, str]] = {
            name: {"state": "idle", "message": ""} for name in PLATFORMS
        }
        self._locks = {name: threading.Lock() for name in PLATFORMS}

    def snapshot(self) -> list[dict[str, str]]:
        result: list[dict[str, str]] = []
        for name, config in PLATFORMS.items():
            item = dict(self.states[name])
            item["name"] = name
            item["label"] = config["label"]
            result.append(item)
        return result

    def start(self, platform: str) -> bool:
        if platform not in PLATFORMS:
            return False
        if not self._locks[platform].acquire(blocking=False):
            self.states[platform] = {"state": "waiting", "message": "登录流程正在进行"}
            return True
        self.states[platform] = {"state": "waiting", "message": "已打开登录窗口，请在浏览器中登录"}
        threading.Thread(target=self._run, args=(platform,), daemon=True).start()
        return True

    def _run(self, platform: str) -> None:
        try:
            self._acquire(platform)
        except Exception as exc:  # noqa: BLE001 - 登录失败必须降级为明确提示
            message = f"自动登录失败: {type(exc).__name__}: {str(exc)[:160]}"
            self.states[platform] = {"state": "fail", "message": message}
            self.log(message)
        finally:
            self._locks[platform].release()

    def _acquire(self, platform: str) -> None:
        config = PLATFORMS[platform]
        browser = find_browser()
        if not browser:
            raise RuntimeError("未找到 Edge 或 Chrome，无法打开登录窗口")

        profile = self.profile_root / platform
        profile.mkdir(parents=True, exist_ok=True)
        args = [
            browser,
            f"--remote-debugging-port={DEBUG_PORT}",
            f"--user-data-dir={profile}",
            "--no-first-run",
            "--no-default-browser-check",
            "--disable-features=Translate",
            config["login_url"],
        ]
        creation = 0x00000008  # DETACHED_PROCESS
        if os.name == "nt":
            creation |= 0x08000000  # CREATE_NO_WINDOW：不要在游戏前面弹控制台
        process = subprocess.Popen(args, creationflags=creation)
        self.log(f"{config['label']} 登录窗口已打开（独立配置 {profile}）")

        try:
            target = self._wait_for_target()
            ws = _WebSocket(target)
            try:
                ws.send(json.dumps({"id": 1, "method": "Network.enable"}))
                self._drain(ws, 1)
                self.states[platform] = {
                    "state": "waiting",
                    "message": f"请在弹出的浏览器中登录{config['label']}，完成后自动保存",
                }
                deadline = time.time() + 300
                next_id = 2
                while time.time() < deadline:
                    ws.send(json.dumps({
                        "id": next_id,
                        "method": "Network.getCookies",
                        "params": {"urls": config["cookie_urls"]},
                    }))
                    reply = self._wait_for_id(ws, next_id)
                    cookies = (reply.get("result") or {}).get("cookies") or []
                    header = cookies_to_header(cookies, platform)
                    if has_login_cookie(header, platform):
                        self._save_cookie(platform, header)
                        self.states[platform] = {
                            "state": "ok",
                            "message": f"已取得{config['label']} cookie 并保存",
                        }
                        self.log(self.states[platform]["message"])
                        return
                    next_id += 1
                    time.sleep(1.5)
                self.states[platform] = {
                    "state": "fail",
                    "message": "等待登录超时（5 分钟），可重试",
                }
            finally:
                ws.close()
        finally:
            try:
                process.terminate()
                process.wait(timeout=3)
            except Exception:  # noqa: BLE001 - 关窗失败不影响已保存的 cookie
                pass

    @staticmethod
    def _http_json(url: str, timeout: float = 2.0) -> Any:
        with urllib.request.urlopen(url, timeout=timeout) as response:
            return json.loads(response.read().decode("utf-8", "replace"))

    def _wait_for_target(self, timeout: float = 20.0) -> str:
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                targets = self._http_json(f"http://127.0.0.1:{DEBUG_PORT}/json/list")
                for target in targets:
                    if target.get("type") == "page" and target.get("webSocketDebuggerUrl"):
                        return str(target["webSocketDebuggerUrl"])
            except Exception:  # noqa: BLE001 - 浏览器还在启动
                pass
            time.sleep(0.4)
        raise RuntimeError("浏览器调试接口未就绪")

    @staticmethod
    def _drain(ws: _WebSocket, message_id: int) -> None:
        for _ in range(20):
            try:
                reply = json.loads(ws.receive())
            except (RuntimeError, TimeoutError):
                return
            if reply.get("id") == message_id:
                return

    @staticmethod
    def _wait_for_id(ws: _WebSocket, message_id: int) -> dict[str, Any]:
        for _ in range(40):
            reply = json.loads(ws.receive())
            if reply.get("id") == message_id:
                return reply
        return {}

    def _save_cookie(self, platform: str, header: str) -> None:
        data: dict[str, Any]
        try:
            data = json.loads(self.settings_path.read_text(encoding="utf-8"))
        except Exception:  # noqa: BLE001 - 损坏配置用最小结构重建
            data = {"providers": {}}
        providers = data.setdefault("providers", {})
        node = providers.setdefault(platform, {})
        node["cookie"] = header
        node["enabled"] = True
        self.settings_path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
        self.log(f"{platform} cookie 已写入 {self.settings_path.name}")
