# MusicPlayer

《暗黑地牢》游戏内音乐播放器。由 DDModLoader 加载，xmake 构建。

已实机验收：FMOD 音乐总线静音（`bus:/all_sum/music`，音效与语音不受影响）、独立本地音频播放、
本地桥接协议、离线单测。现在**插件随游戏自动启动桥接并显示原生控制台**，不再需要手动开服务或开网页；
浏览器页面保留为兼容入口。网易云 / QQ 音乐支持一次弹窗登录、自动保存 cookie（详见第五节）。
四个在线平台只使用公开/账号有权访问的内容，不绕过 DRM；无凭据或无版权时明确提示，不假装能播。

## 一、它做什么

| 能力 | 状态 | 说明 |
| --- | --- | --- |
| 播放时静音游戏音乐 | **实机验收通过** | IAT hook 捕获 FMOD Studio System，`bus:/all_sum/music` SetMute |
| 游戏音效保持原样 | **实机验收通过** | 只动 music 总线，sfx / vo 独立总线不受影响 |
| 播放本地音频 | **实机验收通过** | 用游戏目录的 `fmod.dll` 建独立 low-level System，CreateStream 播放 |
| 搜索 / 收藏 / 切歌 | 已实现 | 游戏内 Win32 原生控制台（多层收纳）+ 热键；浏览器页面为备用 |
| 网易云 / Apple | 已实现，实测通过 | 有权曲目直链 / 30 秒官方预览，缓存到本地后交给 DLL 播放 |
| Spotify | SDK 链路已实现，待账号验证 | 个人非商业 + Premium 走官方 Web Playback SDK；未配置时退回 30 秒预览 |
| QQ 音乐 | 账号收藏 + 播放已实测 | 登录后读取「我喜欢」（实测 3524 首）+ 自建歌单；**改走 M500 MP3 直链**，游戏 FMOD 可解码（旧 C400 M4A 会静音无声） |
| 会员状态 / 会员曲目策略 | 已实现，实测通过 | 标题栏显示当前平台会员状态；会员曲目与下载失败曲目自动顺延到下一首可播曲目，不中断播放 |
| 自动登录取 cookie | 已实现，链路离线验证 | 独立浏览器配置 + 本地 DevTools 读 cookie，不碰现有浏览器数据 |
| 随游戏启动 / 退出 | 已实现，待实机确认 | DLL 自动静默启动 `mods/MusicPlayer/bridge/bridge.py`，退出时结束 |
| 游戏内覆盖层 UI | 未做 | 原生面板是独立窗口，不 hook 游戏渲染，避免破坏全屏 |

## 二、构建（不部署）

```bash
export DKUtilPath="D:/WorkSpace/DKUtil"        # 本机实际路径；也可由 env.sh 从注册表读取
unset DDPath DDPATH DD_DEPLOY                  # 关键：别让构建写进真实安装
xmake f -P D:/workplace/DD.Plugins -p windows -a x64 -m releasedbg -y
xmake build -P D:/workplace/DD.Plugins MusicPlayer
xmake build -P D:/workplace/DD.Plugins musicplayer_test
```

产物在工作目录的 `build/windows/x64/releasedbg/`（`MusicPlayer.dll`、`musicplayer_test.exe`），
**不在** `DD.Plugins/build`。本工程的 `xmake.lua` 没有 `dd.mod`，即使误设 `DD_DEPLOY=1` 也不会自动部署。

## 三、离线单测

```bash
D:/workplace/DD.Plugins/build/windows/x64/releasedbg/musicplayer_test.exe   # 49 项 ALL PASS（DLL 侧）
python D:/workplace/DD.Plugins/MusicPlayer/bridge/test_bridge.py             # 61 项 ALL PASS
python D:/workplace/DD.Plugins/MusicPlayer/bridge/test_cookie_helper.py      # 9 项 ALL PASS
python D:/workplace/DD.Plugins/MusicPlayer/bridge/test_spotify_auth.py       # 11 项 ALL PASS
```

覆盖：cfg 默认值 / 非法值回落 / 模板不覆盖 / 新增自动启动项 / IAT 槽定位与失配拒绝 / JSON 协议往返与坏报文；
桥接侧 mock HTTP 覆盖四个平台搜索解析、QQ 账号歌单/收藏读取与 vkey 响应键、播放 URL、缓存、无版权/空结果提示、禁用平台不发请求；
登录助手覆盖 cookie 域名过滤、登录标记判定、写入 settings.json；
Spotify 助手覆盖 PKCE、授权 URL、state 校验、token 保存与刷新。
**离线 PASS 只证明字节与纯逻辑，不证明游戏里生效。**

## 四、配置

首次启动后在 `<游戏根目录>\DDModLoader\cfg\MusicPlayer.cfg` 生成模板，**之后不再覆盖**。

| 键 | 默认 | 作用 |
| --- | --- | --- |
| `enabled` | `1` | 总开关，随游戏默认启动；改 0 时完全空转，不 hook、不播、不连桥 |
| `mute_game_music` | `1` | 播放期间静音游戏音乐总线 |
| `restore_on_stop` | `1` | 预留：停止后恢复（当前 SetMute(false) 路径已实现） |
| `hotkeys` | `1` | 游戏内热键 |
| `music_bus_paths` | `bus:/all_sum/music,bus:/music,bus:/Music,bus:/Master/Music,bus:/Master/music` | 按序探测，取第一个 GetBus 成功的；第一项是实测真实路径 |
| `bridge_host` / `bridge_port` | `127.0.0.1` / `17321` | 桥接服务地址 |
| `bridge_ui_port` | `17322` | 原生控制台 / 浏览器页面读取的 HTTP 端口 |
| `auto_start_bridge` | `1` | DLL 加载时静默启动随插件部署的桥接；已有桥接则复用 |
| `show_panel_on_start` | `1` | 启动时显示原生控制台；改 0 后用热键呼出 |
| `bridge_python` | 空 | Python 解释器绝对路径；仅当随包 `bridge/runtime/pythonw.exe` 缺失时才生效，平时留空即可 |
| `volume` | `0.5` | 本插件播放音量，默认 50%；音量条调整后自动写回 |
| `lyric_subtitle` | `1` | 歌词走游戏原生风格字幕层；0 = 只在控制台显示 |
| `lyric_subtitle_position` | `top` | 字幕位置：`top` 屏幕上 / `bottom` 屏幕下 |
| `lyric_color` | `F0E8D6` | 歌词颜色，6 位十六进制 RGB |
| `lyric_translation` | `0` | 1 = 在原文下方显示中文翻译（网易云 / QQ） |
| `play_mode` | `sequence` | 播放模式：`sequence` 顺序 / `shuffle` 随机 / `loop` 循环 |

热键：`Alt+M` 显示/隐藏控制台（全局热键，被占用时退化为轮询）；
其余需同时按住 Ctrl+Alt：`Home` 播放/暂停、`End` 停止、`←` 上一首、`→` 下一首、`↑/↓` 音量 ±0.05。

## 五、控制台与自动登录

**主入口是游戏内原生窗口**：启动游戏后自动出现并对齐到游戏客户区左上角（`Alt+M` 隐藏/呼出），
半透明深色圆角玻璃风格（alpha 236、圆角、自绘按钮与列表），标题栏可拖动。
面板是游戏主窗口的**附属（owned）窗口**：始终排在游戏窗口上方，但不带 `WS_EX_TOPMOST`，
不会全局置顶、不抢游戏焦点；切到其他程序时随游戏一起沉下去。
采用**多层收纳**布局，把高频与低频操作分层：
- 常驻主层：平台切换（下拉框）、搜索框 + 搜索/全部/收藏、正在播放状态、独立的提示行、
  曲目列表（双击播放）、上一首/播放暂停/下一首/停止、收藏曲目、**播放模式切换按钮**（顺序 → 随机 → 循环，点击轮换）、
  **可拖动音量条** + 音量 +/- 与百分比读数。
  标题栏常驻**当前平台会员状态**（会员金色、非会员灰色），切到哪家显示哪家。
  音量由桥接统一下发到游戏侧 FMOD 通道（状态推送携带 volume），音量条、网页滑块与 ± 按钮共用同一数值，
  调整后自动保存为下次启动的默认音量（首次 50%）。
- 可折叠账户层：点标题栏「账户 ▾」展开，内含登录网易云/QQ/Spotify、播放器、QQ收藏与登录状态；
  再点「账户 ▴」收起，列表自动伸展。默认收起，主界面保持清爽。
- 可折叠设置层：点「设置 ▾」展开（与账户层互斥），集中管理静音游戏 BGM、歌词字幕开关与位置、
  **中文翻译**、**歌词颜色**、随游戏显示面板 / 启动桥接、四个平台的启用状态、本地曲库目录；
  点「保存设置」后立即生效，并同步写回 `MusicPlayer.cfg` 与 `bridge/settings.json`，重启仍保持。
- 会员曲目在列表里以**金色**显示并带 `[会员]` 前缀；非会员遇到 QQ 会员曲会先尝试从网易云找同一首歌
  播放，找不到才提示「需要会员」并**自动顺延**到下一首可播曲目，不中断播放。下载失败（HTTP 错误等）
  的曲目同样先回退网易云、再顺延；只有列表中所有曲目都不可播时才给出明确提示。
  绝不绕过 DRM 或转发会员专属流。
- **手动切歌始终优先**：自动顺延如果卡在下载，此时你手动点歌/上一首/下一首会立刻分配新「切歌代号」，
  旧顺延恢复后发现代号失效立即停手，绝不会把你刚切到的能播曲目再切走。
- **QQ 失败回退网易云**：QQ 直链下载失败（HTTP 错误等）、或 QQ 会员曲因非会员无法播放时，
  按「歌名+歌手」从网易云找同一首歌的可播版本顶上（网易云有权曲目无需会员），曲目身份不变。
  **这是内部兜底，不受设置里「网易云」启用开关影响**——公开搜索/播放接口无需 cookie，即使你没启用网易云、
  没登录网易云账号，回退依然生效；启用开关只决定网易云是否出现在你的搜索来源里。
  优先严格匹配歌名+歌手；若只有同名不同版本（翻唱/现场版等），去掉歌名括号后缀后再匹配，
  并明确提示「可能非原唱」，不会悄悄换成别的歌。匹配不上或网易云也无版权才提示原因并继续顺延。

它不 hook 游戏渲染，只是绑定到游戏窗口的附属小窗口：既不会被游戏盖住，也不会全局置顶。

**播放错误提示**：会员拦截、无可用直链、无可播曲目等错误**只在播放器面板的独立提示行显示**（红色），
**8 秒后自动消失**；错误出现时播放会顺延到下一首可播曲目，不会停下来。提示不再占用歌词字幕层，
绝不会盖住歌词。新的错误会覆盖旧提示。「已读取 QQ 账号…」等常驻信息
只出现在账户层状态行，不会被误判为播放错误。
**歌词字幕**：桥接从网易云/QQ 拉取 LRC 并缓存；QQ 歌词接口常只有原文、`trans` 为空（尤其中文译文），
开启「中文翻译」时会按标题/歌手从**网易云公开歌词接口跨源补齐中文译文**（严格匹配歌名与歌手，匹配不上宁可不显示）。
歌词补拉在后台线程进行，切歌不等外网。字幕层每 200ms 重绘，按时间滚动显示当前行。
播放进度以**桥接本地单调时钟**为准，游戏侧上报的 FMOD 位置只作校准：即使某些环境 FMOD 位置查询恒为 0，
歌词仍能平滑推进。切换中文翻译开关会立即重载歌词，开启时补拉译文、关闭时回到纯原文。
字幕层为**完全透明无框的纯文字**（透明色键，无底色、无边框），可置于屏幕上方或下方；
开启「中文翻译」后原文下方多一行翻译，颜色由 `lyric_color`（6 位 RGB）决定。
「设置已保存并生效」等确认只出现在播放器面板，不会占用歌词位置。
**音量条**：拖动与直接点击轨道都会生效（统一从滑块实际位置读取），调整后自动写回默认音量。
**音频下载备用与切歌速度**：QQ 直链一次取回 vkey 返回的**全部 CDN host**，这些 host **并行竞速**，
首个可用即返回（慢/被限制的 host 不再拖住整首歌），保留 purl 签名查询；再叠加更换 UA/Referer、强制 HTTPS 等通道，
单曲各通道全部失败时会自动顺延到下一首曲目，不会中断播放。vkey 签名在 30 分钟内缓存复用，切走再切回不再发外网请求。
播放当前曲时会在**后台预取下一首**音频，正常顺序/循环播放时点「下一首」多能直接命中缓存、立即切歌；
随机模式在预取时先选定下一首并记住，点歌同样能命中缓存。lyric 加载同样在后台，不阻塞切歌。
游戏没有开放字幕文本注入 API，因此这一层由插件绘制，不修改游戏内存、不破坏 VO 字幕。
窗口 UI 与自绘按钮/列表/标题栏统一使用微软雅黑字体。

浏览器页面 `http://127.0.0.1:17322/` 仍可用，作为兼容/备用入口；不需要手动启动桥接。
桥接由 DLL 自动从 `<游戏根目录>\mods\MusicPlayer\bridge\bridge.py` 静默启动，
已有服务则直接复用；游戏退出或空闲 90 秒后自动结束。
**玩家无需安装 Python**：mod 内自带 `bridge\runtime\`（Python 3.13 嵌入式运行时，约 21 MB），
DLL 总是优先用它启动桥接；只有 runtime 缺失时才按 `bridge_python` 或系统 Python 查找。
运行时已包含 `_ssl.pyd` 与 OpenSSL 库，可直接访问 HTTPS 平台接口。

**自动获取 cookie**：在控制台点「登录网易云」或「登录 QQ」后，会用**独立的浏览器用户配置**
（`%APPDATA%\DDMusicPlayer\browser-profile\`）打开平台登录页。用户正常登录一次，
桥接通过本机 DevTools 协议读取该独立配置里的 cookie，过滤域名后写入 `%APPDATA%\DDMusicPlayer\settings.json` 并自动启用平台。
不读取、不解密用户现有浏览器的 cookie 数据库；cookie 只留在本机，不上传。
登录成功后可立即搜索/播放；过期后重新点一次按钮即可。

玩家数据（settings.json / favorites.json / cache / browser-profile）统一放在 `%APPDATA%\DDMusicPlayer\`，
不随创意工坊更新被清掉，也不要求游戏安装目录可写；旧版放在 mod 目录的数据会在首次启动时自动迁移一次。
把本地音乐目录填进 `%APPDATA%\DDMusicPlayer\settings.json` 的 `library_path`，或复制随包的 `settings.example.json`。
文件名形如 `艺人 - 曲名.mp3` 会自动拆成艺人与标题；收藏存在 `%APPDATA%\DDMusicPlayer\favorites.json`（完整曲目信息，离线/在线通用）。
在线播放的音频缓存在 `%APPDATA%\DDMusicPlayer\cache\`，插件拿到的始终是本地路径。

### 五个音源说明

| 来源 | 凭据 | 可播内容 | 实测 |
| --- | --- | --- | --- |
| `local` | 无 | 本地目录全部音频 | ✅ 中文 ogg / mp3 |
| `netease` | 无需 cookie 可搜可播有权曲目；会员曲目填 cookie | 平台返回的临时直链 mp3 | ✅ 搜索 20 条、有权曲目下载+播放 |
| `apple` | 无（可填 country） | iTunes Search API 的 30 秒官方预览 | ✅ 搜索 20 条 |
| `spotify` | Premium 账号 + 自建应用 client_id（PKCE，无需 client_secret） | 官方 Web Playback SDK 完整播放；未授权时退回 30 秒预览 | SDK 已下载到 `bridge/spotify-player.js`，授权/播放器端点冒烟通过，待你的账号实机验证 |
| `qq` | 登录后自动带 cookie | 账号「我喜欢」/自建歌单 + `musicu.fcg` 搜索 + **M500 MP3 直链** | 真实 cookie 实测：48 个歌单、我喜欢 3524 首、MP3 直链下载且游戏 FMOD 解码成功 |

**QQ 格式要点**：游戏自带 FMOD 不支持 M4A/AAC（`createStream` 返回 19 = 格式不支持），
旧实现请求 C400 `.m4a` 会「只静音不发声」。现在优先请求 `M500{mid}.mp3`（192kbps MP3），
实测 `createStream` 返回 0、能正常发声。搜索接口返回 `mid`/`name`/`pay.pay_play`，
歌单接口返回 `songmid`/`songname`/`pay.payplay`，两者都已兼容；会员曲目靠 `pay_play=1` 标记。

**会员状态**：QQ 用 `VipLogin.VipLoginInter/vip_login_base` 的 `identity.vip` 判定（实测当前账号 `vip=0` 非会员、2026-11-13 过期）；
网易云用 `/api/w/nuser/account/get` 的 `vipLevel`；Spotify/Apple 只有预览，标注「无需会员」。
会员曲目策略：非会员遇到会员曲目提示后自动顺延到下一首可播曲目，绝不绕过 DRM 或转发会员专属流。

Spotify 这一点按官方条款说清楚：
- [官方 Web Playback SDK 文档](https://developer.spotify.com/documentation/web-playback-sdk/)写明
  **非商业用途不需要商业授权**，但要求：用户自己的 **Premium 账号**、在开发者后台注册应用取得 `client_id`、
  用户完成 OAuth 授权。SDK 是浏览器端 JS，音流由浏览器播放，不能交回我们的 FMOD 播放器。
- 本 mod 的做法：点控制台「登录 Spotify」→ 本地 PKCE 授权 → 点「播放器」打开本地播放器页 →
  在控制台搜索并播放；SDK 设备就绪后，游戏侧只静音原版 BGM，不再调用本地 FMOD。
- 没有 client_id 或不是 Premium 时，自动退回 iTunes/Spotify 的 30 秒公开预览。

Apple 这边不同：MusicKit 完整播放需要加入 Apple Developer Program 并用私钥签发 developer token，
iTunes Search API 的 30 秒预览则无需任何凭据；所以当前 Apple 只做预览，除非你提供开发者凭据。

协议：TCP 一行一个 JSON。插件连上后发 `{"t":"cmd","cmd":"hello"}`；桥推 `{"t":"status",...}`，
其中 `path` 是插件能直接 CreateStream 的本地路径。字段定义见 `src/Protocol.h`，两侧共用。

## 六、日志

`<游戏根目录>\DDModLoader\log\MusicPlayer.log`

| 日志 | 含义 |
| --- | --- |
| `enabled=0 ...; no patch, no playback, no bridge` | 安全空转，符合预期 |
| `bridge started: pid=... script=...` | 已自动拉起随插件部署的桥接 |
| `bridge already listening ...; reuse it` | 已有桥接，直接复用 |
| `bridge script not found` / `python interpreter not found` | 自动启动失败，检查 `mods/MusicPlayer/bridge/`（含 `runtime/`）与 `bridge_python` |
| `IAT hook installed at base+RVA ...` | IAT 替换完成 |
| `IAT slot mismatch ...; NOT patching` | exe 版本/插件冲突，未写任何字节 |
| `FMOD Studio music bus resolved: bus:/...` | 总线路径命中（记下它） |
| `game music bus muted / restored` | 静音切换成功 |
| `no music bus matched` | cfg 路径都不对，音乐不会被静音 |
| `[DIAG] ...` | 每 10 秒一次：hook 次数、播放次数、连接状态 |

`hook=0` 说明 hook 没被调用；`hook>0` 但没有 `bus resolved` 说明总线路径不对。

## 七、部署与回退

**当前状态：已部署到真实安装**（2026-12-05 22:56 更新），Dev 目录不参与。

- DLL：`D:\Program Files (x86)\Steam\steamapps\common\DarkestDungeon\mods\MusicPlayer\MusicPlayer.dll`
- 桥接：`...\mods\MusicPlayer\bridge\`（`bridge.py` / `providers.py` / `cookie_helper.py` /
  `spotify_auth.py` / `spotify-player.js` / `settings.example.json` / `runtime\`）
- 玩家数据：`%APPDATA%\DDMusicPlayer\`（settings.json / favorites.json / cache / browser-profile；不在游戏目录内）
- 加载器：`DDModLoader\cfg\DDModLoader.cfg` 追加了 `1|<上述绝对路径>`
  （原文件已备份为同目录 `DDModLoader.cfg.musicplayer-bak-<时间戳>`）
- 插件配置：`DDModLoader\cfg\MusicPlayer.cfg`，`enabled=1` + 自动启动/原生面板已开启
  （本次更新前已备份为 `MusicPlayer.cfg.musicplayer-bak-<时间戳>`）

部署后要做的事：

1. 直接启动游戏；桥接与原生控制台会自动出现，无需手动开服务；
2. 看 `<游戏根目录>\DDModLoader\log\MusicPlayer.log`，应有 `bridge started: pid=...`、
   `IAT hook installed at base+RVA ...`、`FMOD Studio music bus resolved: bus:/...`；
3. 在原生控制台添加本地曲库（或先点登录网易云/QQ），播放曲目确认游戏音乐消失、音效仍在；
4. `Alt+M` 可随时隐藏/呼出控制台。

桥接启动失败时插件仍会加载，但不会有 `status`，因此不会静音游戏音乐——这是安全行为。

注意：本机 `rig.py verify-real` 在本次工作开始前就报告
`真实安装的 _windows/win64/dbghelp.dll 和基线不同`（加载器/调试 DLL 的既有改动），
这不是 MusicPlayer 造成的，别把它当成新回归。

回退层级：`MusicPlayer.cfg` 改 `enabled=0` → `mute_game_music=0` →
`DDModLoader.cfg` 把该行改成 `0|<绝对路径>` → 移走 DLL（备份的 cfg 可直接还原）。

### 2026-12-05 首次启动闪退的排查记录

现象：18:58:46 Darkest.exe 崩在 `ucrtbase.dll+0x26cf1`（c0000005）。

结论：**这次不是 MusicPlayer 造成的**。证据：

- `MusicPlayer.log` 写的是 `enabled=0 ... no patch, no playback, no bridge`——插件当时完全空转，
  没装 hook、没播放、没连桥接。
- 根因是代码里的路径 bug：`GamePaths` 少算一层，把 `gameRoot` 算成 `<root>\_windows`，
  于是读到了 `<root>\_windows\DDModLoader\cfg\MusicPlayer.cfg`（插件自动生成、默认 `enabled=0`），
  而不是真实安装根目录的 `DDModLoader\cfg\MusicPlayer.cfg`（我们写的 `enabled=1`）。
- 崩溃发生在加载完成后约 79 秒的 mod 数据阶段，`app.log` 末尾是大量自定义 mod 的
  `MonsterClass missing display name` / `Effect ... undefined buffs`，与插件无关。

修复：抽出纯函数 `Config::GameRootFromExe`（`parent^3`），加了回归单测，重新构建并覆盖部署。
`<root>\_windows\DDModLoader\cfg\MusicPlayer.cfg` 是错误路径下生成的残留文件，可忽略或删除。

**再次崩溃时怎么快速判断**：看 `MusicPlayer.log` 最后一行。
`enabled=0 ... no patch` 表示插件空转、不是它；出现 `IAT hook installed` 后崩溃才需要怀疑插件。
快速禁用：把 `DDModLoader.cfg` 里 MusicPlayer 那行的 `1|` 改成 `0|`，重启即可。

### 2026-12-05 19:04「桥接开了但没静音、没播放」的排查记录

现象：桥接已连接（`bridge(conn=1,...status=6,title='東京フラッシュ_H')`），
但 `fmod(hook=0,...)`、`play(fail=1,ready=false)`。

定位到两个真 bug（都已修）：

1. **IAT 定位永假**：`PeUtils::ImportDirectoryRva` 用 4 字节读 optional header 的 Magic，
   把后面的 linker version 一起读进来（真实 PE 得 `0x330E020B`，不是 `0x20B`），
   于是永远返回 0，`FMOD Studio update IAT slot not found`。
   合成单测里 linker version 是 0 才没暴露。修复：改读 2 字节，并给合成 PE 填上非 0 的
   linker version 做回归；新增 `tools/pe_probe.cpp` 用真实 `Darkest.exe` 验证，
   现实测定位到 `IAT RVA=0xC735B8`。
2. **`FMOD_System_Create` 参数错**：FMOD 2.x 的第二个参数是 `headerVersion`（FMOD_VERSION），
   不是 headless。游戏是 2.3.14 (build 164239)，正确值 `0x0002030E`；
   传 1 参或传 0 都会得到 result=20 (ERR_HEADER_MISMATCH)。
   用 ctypes 加载游戏 `fmod.dll` 实测：create→init→createStream(中文 ogg 路径)→playSound→
   isPlaying=1 全链路通过；双 System 共存（游戏 A +  ours B）create/init/update 也都为 0。
   修复：`FnSystemCreate(void**, unsigned)` 传 `0x0002030E`，错误码进日志。
   独立 System 优先，借用游戏 core system 仅作兜底；补了 10ms tick 线程推进独立 System 的流。

`tools/pe_probe.exe` 用法：`pe_probe.exe <Darkest.exe 路径>`，输出 import dir RVA 与槽 RVA。

### 2026-12-05 19:39「能播放但原版背景音乐不停」的排查记录

现象：`IAT hook installed at base+RVA C735B8`，hook 每帧都在跑（`hook=6038`），
播放也成功（`plays=1`），但日志反复出现 `no music bus matched`，`bus=0,mute=0`。

根因：cfg 里四个候选总线名都不是游戏的真实路径。用 ctypes 加载游戏 `fmodstudio.dll`，
在外部进程加载 `master_bank.strings.bank` + `master_bank.bank`，调用
`FMOD_Studio_Bank_GetBusCount/GetBusList/Bus_GetPath` 枚举出 40 条真实总线，
音乐总线是 **`bus:/all_sum/music`**（子总线：`mus_exploration`、`mus_camp`、`victory`、`siren`），
音效/语音分别是 `bus:/all_sum/sfx`、`bus:/all_sum/vo`，互不包含。
用 `FMOD_Studio_Bus_SetMute` 实测该路径静音/恢复均生效。

修复：
- cfg 与代码模板的 `music_bus_paths` 首位改为 `bus:/all_sum/music`；
- 总线解析失败后不再一次性锁死，改为每 120 次 hook 调用（约 2 秒）重试，
  防止首次播放时 bank 尚未加载导致永久失配。

已重建、单测 ALL PASS、部署真实安装（sha256 前 16 位 `b7f9790bb6b62cf1`），
并更新了真实安装的 `MusicPlayer.cfg`。

## 八、事实等级与边界

- `[实机验收]` 播放本地音频、游戏 BGM 静音且音效不受影响（用户 19:39 后确认「没问题了」）。
- `[已离线验证]` 真实总线名 `bus:/all_sum/music` 由 bank 枚举得到，SetMute 在外部进程实测生效。
- `[已离线验证]` 独立 FMOD System 的 create/init/stream/play、双 System 共存、IAT 定位。
- `[已离线验证]` 自动登录链路：独立 Edge 配置 + DevTools `Network.getCookies` 可取回 cookie 响应；
  cookie 过滤 / 保存 / 登录标记判定 9 项单测通过。
- `[已用真实 cookie 验证]` QQ 账号主页解析、48 个歌单、「我喜欢」3524 首、vkey 直链下载成功；
  桥接 `/api/favorites?source=qq` 实测返回 3496 首并给出「3496/3524」提示（28 首无有效 songmid 被跳过；默认上限 5000 首）。
- `[待本次实机确认]` 半透明深色圆角窗口在真实游戏里的显示效果、自动启动桥接与一键登录按钮；
  C++ 编译/单测与桥接冒烟不能替代启动游戏看窗口。
- `[文档]` 在线平台的可用性取决于账号授权与 DRM；本插件不绕过任何保护机制。
