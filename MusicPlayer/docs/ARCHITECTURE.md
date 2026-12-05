# 架构

## 分层

```
bridge.py (独立进程)
  TCP :17321  ──status/path──▶  MusicPlayer.dll ──IAT hook──▶ 游戏 FMOD Studio System
  HTTP :17322  ◀──搜索/收藏──   配套窗口(浏览器)                  └─ music bus SetMute
                                      │
                                      └──独立 fmod.dll low-level System ──▶ CreateStream 播放
```

- **游戏侧 DLL**：只由 DDModLoader 的 `LoadLibraryW` 加载。`DllMain` 只创建线程，不做 IO/hook。
- **桥接服务**：独立进程，处理账号、曲库、搜索、收藏、状态；不注入游戏，不绕过 DRM。
- **配套窗口**：浏览器页面，通过 HTTP 操作桥接服务。

## 时序

1. `DllMain(DLL_PROCESS_ATTACH)` → `CreateThread` → 初始化日志 → `Hooks::Install`。
2. `Install` 读 cfg；`enabled=0` 直接返回（安全空转）。
3. 三个功能各自独立降级：
   - `FmodControl::Install`：定位并替换 IAT 槽；失败只跳过静音。
   - `Playback::Initialize`：加载游戏目录 `fmod.dll`，建独立 System；失败只跳过播放。
   - `BridgeClient::Start`：连桥接服务，收状态与热键。
4. 游戏每帧调用 `FMOD::Studio::System::update()`，经 IAT 进入 `HookedStudioUpdate`：
   - 无条件 `hookCalls++`；
   - 记下 `this`（即 Studio System 指针）；
   - 若静音标志变化，在同一线程调 `FMOD_Studio_System_GetBus` / `FMOD_Studio_Bus_SetMute`；
   - 调原函数。
5. 桥推 `status` → 控制线程：`state=playing` 时置静音请求；`path` 变化时 `Playback::Play`。

## 为什么用 IAT hook 而不是内联 detour

`[代码]` `Darkest.exe` 从 `fmodstudio.dll` 导入
`?update@System@Studio@FMOD@@QEAA?AW4FMOD_RESULT@@XZ`（导入序号 33，IAT RVA `0xC735B8`）。
IAT 替换：

- 不需要 stolen bytes / trampoline，不受 `fmodstudio.dll` 与主模块距离 >2GB 影响；
- 可恢复：保存槽值与页保护，Shutdown 原样写回；
- 可全有或全无校验：槽当前值必须等于 `GetProcAddress` 得到的真实导出地址，
  且 `FMOD_Studio_System_GetBus` / `FMOD_Studio_Bus_SetMute` 都存在，否则一字节不写；
- 扫描 PE 导入表按名字定位，而不是写死 RVA，exe 更新后仍可工作。

## 为什么调用 FMOD 发生在游戏音频线程

`HookedStudioUpdate` 在游戏自己的音频线程执行；把 GetBus/SetMute 放在这里，
避免控制线程与游戏线程并发操作 FMOD Studio 对象。控制线程只改一个 `std::atomic<bool>`。

## 协议边界

| 方向 | 消息 | 字段 |
| --- | --- | --- |
| 插件 → 桥 | `{"t":"cmd","cmd":"hello|toggle|next|prev|pause|stop|volume","arg":"..."}` | `arg` 仅 volume 使用 |
| 桥 → 插件 | `{"t":"status","state":"playing|paused|stopped","title","artist","source","id","path","pos_ms","duration_ms"}` | `path` 为空表示无可播放内容 |

两侧共用 `src/Protocol.h` 的字段定义；桥接侧用 Python 复制同一套字段并在单测中验证往返。

## 已知取舍

- 本地播放用独立 low-level System，而不是把流塞进游戏 Studio System：改动面小、可独立关闭。
- 桥接解析的在线音频先落到本地缓存文件再把路径给插件；`CreateStream` 读文件，
  因此增量下载/DRM/码流切换都需要后续专门设计。
- 不做游戏内覆盖层：按本轮选择，UI 在配套窗口，游戏内只留热键。
