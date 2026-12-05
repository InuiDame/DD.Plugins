# 0001 - 在线音乐接入放在独立桥接进程

## 背景

需求是网易云、QQ 音乐与至少两个国外平台，带搜索与收藏。这些平台需要账号授权，
曲库受 DRM 与使用条款约束；游戏 DLL 里直接处理凭据、解密或转发受保护音流既不稳妥也不合适。
游戏使用 FMOD Studio 2.3.14，音乐与音效由不同总线承载。

## 被推翻的假设

- 「插件直接调用四个平台的 API 并播放」：不可行。OAuth/Cookie 管理、DRM、码流切换、
  区域限制都不是 DLL 里能可靠完成的事，且会引入不必要的法律风险。
- 「纯 IAT hook 改游戏音量」：只能整体静音，音效会被一起干掉。
- 「内联 detour `FMOD_Studio_System_Update`」：`fmodstudio.dll` 与主模块距离超过 2GB，
  且需要 stolen bytes；IAT 替换更简单、可校验、可恢复。

## 结论

- 游戏侧 DLL 只做三件事：静音游戏音乐总线、播放桥接给出的本地音频、接收热键与状态。
- 桥接进程负责账号、曲库、搜索、收藏、把有权播放的音频缓存成本地文件。
- 双方用本机回环 JSON IPC（TCP `127.0.0.1:17321`）；UI 是浏览器页面（`127.0.0.1:17322`）。
  没用 pywin32 命名管道，是因为本机 Python 无该依赖；回环 TCP 只需标准库，
  且便于跨语言实现与排查。

## 未确证

- 音乐总线的实际名称，需实机日志确认。
- 四个平台各自可用的合法音源形式，需在取得账号凭据后逐个验证。
- 独立 FMOD low-level System 与游戏 System 的音频设备共存情况，需实机验证。

## 后果

桥接服务是多出来的一个进程，用户要启动它；换来的是凭据不进游戏进程、
平台适配器可独立升级、游戏侧 DLL 保持小且可回退。

### 2026-12-05 更新：四个平台适配器已落地

- 适配器独立成 `bridge/providers.py`，网络层是可注入的 `http_get/http_post`，离线单测用 mock。
- 网易云：公开搜索接口 + `song/enhance/player/url/v1` 临时直链（cookie 用于会员曲目），实测有权曲目可下载并用 FMOD 播放。
- Apple：iTunes Search API + 30 秒 `previewUrl`，无需凭据，实测可搜。
- Spotify：Client Credentials + Web API `preview_url`，只播官方预览；完整播放需商业授权。
- QQ：`musicu.fcg` 搜索 + vkey 链路已实现，但接口变动频繁、本机网络下搜索为空，需用户本机 cookie 验证；失败时明确提示。
- 所有可播音频先下载到 `bridge/cache/`，插件只拿本地路径，不接触凭据、不解密 DRM。
- 无版权/无地址/接口失效时明确提示并跳过，绝不假装能播。

### 2026-12-05 20:05 更新：随游戏启动 + 原生控制台 + 自动登录

- 用户反馈「手动开桥接 + 浏览器网页不像随游戏启动的 mod」。结论不是把凭据搬回 DLL，
  而是把桥接**部署进 mod 目录并由 DLL 自动静默拉起**，并在 DLL 内做一个 Win32 原生控制台，
  通过既有 HTTP 端口读取状态、提交动作。浏览器页面降级为兼容入口。
- 控制台不 hook 游戏渲染、不是覆盖层，只是一个置顶小窗口；`Ctrl+Alt+M` 显隐。
  这样全屏游戏不会被注入 UI 破坏，代价是全屏独占时原生窗口可能被遮挡。
- 自动获取 cookie 的边界：用**独立用户配置目录**启动 Edge/Chrome，用户在弹窗里正常登录；
  桥接通过本机 DevTools 协议读取该配置里的 cookie，过滤目标域名后写入 `settings.json`。
  不读取/解密用户现有浏览器数据，不绕过登录或 DRM。cookie 只留本机。
- 桥接增加空闲退出（无插件连接且 90 秒无操作），并在 DLL detach 时结束自动启动的进程，
  让它像普通 mod 一样随游戏生灭；已有桥接时复用，不重复拉起。

### 2026-12-05 20:12 更新：Spotify 官方 SDK（个人非商业）

- 查证官方条款：Web Playback SDK 非商业用途不需要商业授权，但必须用自己的 Premium 账号、
  在 Dashboard 注册应用取得 client_id、由用户完成 OAuth；SDK 是浏览器端 JS，音流在浏览器里，
  无法交回 FMOD。商业流媒体集成仍被明确禁止。
- 因此实现 `bridge/spotify_auth.py`（PKCE 授权、token 刷新、只写本机 settings.json）与
  `bridge/spotify-player.js`（本地加载的官方 SDK）。SDK 文件已直接下载成功，不需要用户 VPN。
- 控制台增加「登录 Spotify」「播放器」按钮。SDK 设备就绪后，从控制台点 Spotify 曲目会走
  Web API 在该设备播放；桥接把 playing 状态推给 DLL，DLL 只静音游戏 BGM，不再调用本地 FMOD。
  播放控制（切歌/暂停/停止）转成 SDK 控制命令，状态由播放器页回报。
- 没配置 client_id / 没 Premium / 未授权时，退回原来的 30 秒公开预览，功能不倒退。
- Apple MusicKit 完整播放需要 Apple Developer Program 与 developer token，当前仍只做 iTunes 预览。

### 2026-12-05 20:40 更新：QQ 账号收藏 + 深色玻璃面板

- 用户反馈「QQ 登录后读取不到收藏」。根因有两个：① 桥接只看本地 `favorites.json`，
  从未请求账号歌单；② QQ vkey 响应实际键是 `req`，代码读的是旧文档里的 `req_0`，
  所以即使拿到收藏也播不了。
- 现在登录后从 cookie 解析 `uin`，用 `fcg_get_profile_homepage.fcg` 找「我喜欢」歌单 id，
  再用 `fcg_ucc_getcdinfo_byids_cp.fcg` 读取曲目（默认上限 5000 首，状态里给出「已读取 n/总数」）。
  账号收藏与本地收藏合并，账号曲目在列表里带星标；`playlist_tracks` 保留按自建歌单 id 读取的入口。
- vkey 同时兼容 `req`/`req_0`，并带上登录态 uin 与 `https://y.qq.com/` Referer。
  用真实 cookie 实测：48 个歌单、我喜欢 3524 首、直链下载 2.2MB 成功。
- 原生面板改为分层窗口 + 圆角区域 + 自绘深色按钮/列表，整体 alpha 236；
  浏览器备用页 CSS 同步为深色半透明圆角。仍不 hook 游戏渲染，只是置顶窗口。

### 2026-12-05 20:55 更新：QQ MP3 直链 + 会员策略 + 多层收纳 UI

- 用户反馈「点播放只有静音没声音」。日志定位到 `FMOD_System_CreateStream failed (19)`
  且文件是 `.m4a`。用 ctypes 实测确认游戏自带 fmod.dll 对 C400 M4A 一律返回 19，
  而 WAV/MP3 返回 0——不是 hook/mode/config 问题，是 FMOD 缺 AAC 解码器。
  一度考虑下载 ffmpeg 转码（113MB 包太慢已中止），最终发现 QQ vkey 显式传
  `filename=[f"M500{mid}.mp3"]` 能拿到 192kbps MP3 直链，实测下载后 `createStream` 返回 0。
  结论：不引入转码依赖，改走 MP3 直链；这是本轮关键决策。
- 同时修掉 QQ 搜索字段名 bug：搜索返回 `mid`/`name`/`pay.pay_play`，代码此前只读
  歌单的 `songmid`/`songname`/`pay.payplay`，导致搜索结果 id 为空、无法播放。现已兼容两套字段。
- 会员状态：QQ 用 `VipLogin.VipLoginInter/vip_login_base`（identity.vip / HugeVip / overdate），
  网易云用 `/api/w/nuser/account/get`（vipLevel），Spotify/Apple 标注试听无需会员。
  曲目 `vip` 标记来自 `pay.pay_play`/`payplay` 或 `action.msgpay`。
  策略：非会员 `_step` 自动切歌跳过会员曲目；用户双击（`play` 带 explicit=True）时
  明确提示「需要会员，当前账号非会员」，不假装能播、不绕过 DRM。
- 原生控制台重构为多层收纳：常驻主层（播放/搜索/列表/会员状态条），
  可折叠账户层（登录/播放器/QQ收藏，默认收起），列表随折叠状态自动伸缩；
  会员曲目金色显示 + `[会员]` 前缀。标题栏会员状态切到哪家显示哪家。
