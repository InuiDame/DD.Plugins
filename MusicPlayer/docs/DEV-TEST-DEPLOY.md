# 开发、验证、部署

## 三层验证

| 层 | 本工程现状 | 能证明 | 不能证明 |
| --- | --- | --- | --- |
| 离线单测 | 已过（39 项） | cfg 逻辑、IAT 定位与失配拒绝、协议往返 | 运行时是否被调用、总线名是否正确、UI 是否正常 |
| 加载自检 | **未做** | 插件被加载、cfg 生成、日志可写 | 游戏表现正确 |
| 实机场景 | **未做** | 静音/恢复/切歌/无冲突 | —— |

汇报时不得把前两层说成「功能可用」。

## 日常循环

```bash
export DKUtilPath="D:/WorkSpace/DKUtil"
unset DDPath DDPATH DD_DEPLOY
xmake f -P D:/workplace/DD.Plugins -p windows -a x64 -m releasedbg -y
xmake build -P D:/workplace/DD.Plugins MusicPlayer
xmake build -P D:/workplace/DD.Plugins musicplayer_test
<builddir>/musicplayer_test.exe
python -m py_compile D:/workplace/DD.Plugins/MusicPlayer/bridge/bridge.py
```

`builddir` 是当前工作目录下的 `build/windows/x64/releasedbg`，以 `xmake show -P D:/workplace/DD.Plugins` 输出为准。

## 加载自检（下一步）

1. 关闭游戏。
2. 复制 DLL 到测试目录 `DarkestDungeon_Dev\mods\<mod>\`，在 `DDModLoader.cfg` 启用。
3. 用 `rig.py run --seconds 45` 拉起，只到主菜单。
4. 检查 `DarkestDungeon_Dev\DDModLoader\log\MusicPlayer.log`：
   - 应有 `enabled=1`、`IAT hook installed at base+RVA ...`；
   - `[DIAG]` 的 `hook` 应随时间增长。
5. `rig.py save-log <名字>` 留证。

## 实机场景（下一步）

1. 启动桥接服务，浏览器打开配套窗口，添加本地音乐目录。
2. 进入游戏任意场景，播放一首本地曲目。
3. 确认：游戏音乐消失、音效仍在、暂停/切歌/音量热键有效、退出后游戏音乐恢复。
4. 记录实际命中的 `bus:/...` 路径并回填 cfg。

## 部署纪律

- 本插件 `xmake.lua` 没有 `dd.mod`，默认**不部署**；`DD_DEPLOY=1` 也不会自动复制。
- 真实安装绝不用于验证。测试目录由 `rig.py` 管理。
- 每次操作后 `rig.py status` + `rig.py verify-real`。
- 本机 `verify-real` 已存在一条基线差异（`dbghelp.dll`），是工作开始前就有的状态，
  不要误判为本次回归；也不要试图「修复」它——那不是本插件职责。

## 排错

| 现象 | 先看 | 处置 |
| --- | --- | --- |
| 没有日志 | `DDModLoader.log` | DLL 没被加载：路径 / `DDModLoader.cfg` / 依赖缺失 |
| 只有 `enabled=0` | `MusicPlayer.cfg` | 改 `enabled=1` 并重启 |
| `IAT slot mismatch` | 日志槽值与期望值 | exe 版本不符或被别的插件改了；不 patch 是设计行为 |
| `no music bus matched` | cfg 的 `music_bus_paths` | 用实际 bank 的 VCA/Bus 名补齐，重启验证 |
| `hook` 不涨 | `[DIAG]` | IAT 替换没生效或 `System::update` 未被调用 |
| 游戏音乐没停但 `muted` 已打印 | 总线选择 | 命中的可能不是音乐总线，换候选路径 |
| 有音乐没声音 | `Playback` 统计 | `fmod.dll` 导出绑定失败或路径不可读；看 WARN |
| 桥连不上 | `bridge.py` 输出 | 端口占用 / 未启动 / cfg 地址端口写错 |
| 真实目录被动过 | `rig.py verify-real` | 立即停，查 `DDPath` 部署目标 |

## 游戏/FMOD 更新后

重跑 PE 导入扫描（名字匹配仍应命中）→ 重校 GetBus/SetMute 导出 → 重跑全部离线单测 →
测试目录三层验收 → 记录日志留证。校准完成前不写「新版可用」。
