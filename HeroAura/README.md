# HeroAura（让英雄职业也能用两个光环参数）

原版只有怪物职业的 `*.info.darkest` 支持 `battle_modifier:` 里的
`.living_other_enemy_buffs` / `.living_hero_buff_instance_ids`。本插件让**英雄职业的 info 文件**也能写这两个参数，
并在战斗里按同样的机制给队伍施加 buff（来源 `battle_modifier`，与怪物光环相同）。

---

## 1. 用法

在你自己的数据 Mod 里，给英雄职业文件加一行（和怪物写法完全一样）：

```
battle_modifier: .living_other_enemy_buffs "ally_buff_a" "ally_buff_b" .living_hero_buff_instance_ids "foe_debuff"
```

- 文件位置：`<你的MOD>\heroes\<职业名>\<职业名>.info.darkest`
- 也可以写成独立块/独立行；插件按文本找键，不要求一定在 `battle_modifier:` 里。
- 每个参数最多 8 个 buff id；支持引号，引号里可以有空格；遇到下一个 `.参数` 自动停止。
- 游戏自身不认识英雄文件里的这两个键（会忽略），所以**不需要**同时改游戏本体数据。
- 职业 id 取文件所在目录名（小写比较），与 `HeroLevelCap` 一致。
- 改 info 或 DLL 后都要重启游戏。
- 示例见 [`example/example.info.darkest`](example/example.info.darkest)。

### 两个参数在英雄身上的含义

| 参数 | 怪物原版 | 本插件默认（英雄） |
| --- | --- | --- |
| `.living_other_enemy_buffs` | 给其他存活怪物（友方）加 buff | 给**其他存活英雄**（友方）加 buff |
| `.living_hero_buff_instance_ids` | 给存活英雄（敌方）加 buff | 给**所有存活英雄（含自己）**加 buff |

两个参数都按字面目标作用于英雄方。这样 `+生命` 之类的增益写在
`.living_hero_buff_instance_ids` 里才会落到英雄自己身上；如果按旧版的"阵营镜像"理解把它打到怪物，
增益就完全看不到。cfg 里可以把任一参数改成 `monsters` 打到怪物（见下）。

### 光环图标

英雄职业读 `heroes\XXX\ui\XXX.tray_battle_modifier_buff.png`（与原版怪物的 `monsters\XXX\ui\...` 对应）：

原版怪物读 `monsters\XXX\ui\XXX.tray_battle_modifier_buff.png`，英雄职业没有这套路径，插件补上同样的约定：

| 用途 | 路径 |
| --- | --- |
| 友方光环 tray 图标 | `heroes\<职业>\ui\<职业>.tray_battle_modifier_buff.png` |
| 敌方光环 tray 图标 | `heroes\<职业>\ui\<职业>.tray_battle_modifier_debuff.png` |
| 技能覆盖图 | `heroes\<职业>\ui\<职业>.skill_overlay_battle_modifier.png` |

cfg 里的 `tray_icons` 默认 1；若进战斗闪退，改成 0 可立即关掉图标、保留 buff。

图标链路的逆向依据：`4DDC40` 拼三条路径存到 `MonsterClass+0x1258/+0x12D8/+0x1358`，
`4DD420` 用 `385ED0 CreateImage(out4, path, flags)` 把句柄对存到 `+0x1130/+0x1140/+0x1150`；
tray 20/21 的 `6FF590` 在 `6FF7FB`/`6FF829` 用 `4DE3E0(source_class_id)` 查怪物职业表，
查到才取这些句柄。插件用 `write_call_ex<5>` 只替换这两处调用，查不到且哈希属于配了光环的英雄职业时，
返回一个自建类壳，上面填 `CreateImage` 加载的三张英雄路径图片句柄。

---

## 2. 配置

`<游戏根目录>\DDModLoader\cfg\hero_aura.cfg`，首次启动自动生成，之后不覆盖：

| 键 | 默认 | 作用 |
| --- | --- | --- |
| `enabled` | `1` | `0` 时完全不装 hook。没有任何英雄光环参数时插件本来就不装 hook |
| `debug` | `0` | 打开 DKUtil 调试日志 |
| `friendly_target` | `heroes` | `.living_other_enemy_buffs` 的目标；改成 `monsters` 则按字面打到怪物 |
| `hostile_target` | `heroes` | `.living_hero_buff_instance_ids` 的目标；改成 `monsters` 则打到战斗怪物 |
| `include_self` | `0` | 友方光环是否也作用于施加者自己（原版怪物光环排除自己） |

改 cfg 后重启游戏。

---

## 3. 构建与安装

在 `DD.Plugins` 根目录：

```bash
source D:/workplace/DD.ModLoader/tools/env.sh
xmake f -p windows -a x64 -m releasedbg -y
env -u DDPath -u DD_DEPLOY xmake build hero_aura
env -u DDPath -u DD_DEPLOY xmake build hero_aura_test
build/windows/x64/releasedbg/hero_aura_test.exe "<游戏根目录>\_windows\win64\Darkest.exe"
```

**构建脚本刻意不部署**：不设 `dd.mod`，没有 `after_build`，任何情况下都不会自动写游戏目录。
手动安装（先关游戏）：

1. 把 `hero_aura.dll` 复制到 `<游戏根目录>\mods\DD Mod Lib\`
2. 把 `mod/hero_aura.cfg` 复制到 `<游戏根目录>\DDModLoader\cfg\`（已有 cfg 不覆盖）
3. 启动游戏；`DD Mod Lib` 里的 DLL 由加载器强制加载，不需要在游戏 Mod 列表里勾选

日志：`<游戏根目录>\DDModLoader\log\hero_aura.log`。

**回退**：cfg 里 `enabled=0` 只关本插件；删除 `mods\DD Mod Lib\hero_aura.dll` 完全卸载；
删掉自己 Mod 里的那行参数也能让对应职业恢复原版行为。

---

## 4. 实现与逆向依据

基准：`_windows/win64/Darkest.exe`，SHA1 `9db2d73b89aa034e2055df65a139403e18df641f`，ImageBase `0x140000000`。
以下 RVA 均为 `[静态]`（反汇编 + Ghidra 反编译确认），未做战斗内场景实测。

| RVA | 作用 |
| --- | --- |
| `4D9060` | `MonsterClass::LoadDefinitionObjectInternal`，解析两个参数 |
| `4DBBD0` | 读最多 8 个 id、按 `h = h*53 + byte` 哈希、push 到 `vector<uint32>` |
| `MonsterClass+0xFA0` | `.living_other_enemy_buffs` 的哈希向量 |
| `MonsterClass+0xFB8` | `.living_hero_buff_instance_ids` 的哈希向量 |
| `76C390` | 施加函数：`(Actor** source, Actor* target, vector<uint32>* ids)`；从库复制定义，设 `source=25(battle_modifier)`、`duration=-1`、`duration_type=7`、source guid/class id，再调目标槽位 13 `AddBuff` |
| `767FE0` / `768025` |怪物光环循环：`+0xFB8` 的向量给 Raid+8 的所有英雄；`+0xFA0` 的向量给 Raid+0x48D0 的所有其他怪物 |
| `118E2C8` | `Raid::Current`；英雄表 `+8`，内嵌 Battle 的怪物表 `+0x48D0` |
| `4DDC40` / `4DD420` | 怪物图标路径写死为 `monsters/%s/ui/...`，加载后把图标句柄对存进 `MonsterClass+0x1130/+0x1140/+0x1150` |
| `6FF7FB` / `6FF829` | tray 20/21 的两次类哈希查表（`4DE3E0`），查到才取上面的图标句柄；英雄职业不在表里，所以原版不显示图标 |
| `385ED0` | `CreateImage(outPair, path, flags)`，插件用它加载英雄版图标 |

做法：

1. 工作线程扫描 `heroes`、创意工坊、`mods` 下的 `*.info.darkest`，按职业 id 建表（高优先级覆盖低优先级）。
2. 全有或全无校验：施加函数入口模式、两个光环调用点都指向它、`Raid::Current` 引用、偷取的 6 字节；任一项不符就不写任何字节。
3. 在 `76C390` 入口打 6 字节 detour，只在返回地址属于那两个光环调用点时行动；其余调用原样转发。
4. 对每个配置了光环的英雄，直接调用游戏的 `76C390` 给目标施加同样的 buff。调用前按
   `(buff id 哈希, source=25)` 检查目标已有条目，避免每回合重复叠加。
5. 图标用 `write_call_ex<5>` 只替换 tray 的两次类哈希调用：怪物查到就原样返回；查不到且哈希属于
   配置了光环的英雄职业时，返回一个自建的“类壳”，其 `+0x1130/+0x1140/+0x1150` 放 `CreateImage`
   加载的图标句柄对。不 hook `4DE3E0` 本体（首指令是 rip 相对，偷不得）。
6. 不写游戏对象内存、不改游戏容器；hook 失败只影响本插件，游戏原有怪物光环仍走原函数。

---

## 5. 验证状态

- **离线单测**：`hero_aura_test` 全部通过（解析、哈希、8 个上限、`.param` 边界、七组特征码在原版 exe 上唯一命中）。
- **加载自检**：`hero_aura.log` 能出现 `hero aura from info: ...` 与 `installed: apply +76C390 ...`，游戏正常启动到主菜单。
- **首次战斗实测（2026-11-28 19:39）闪退，已定位并修复**：
  - Windows 事件日志：`hero_aura.dll` 偏移 `0x37538` 处 `0xC0000005`，约 3 秒后 `Darkest.exe`
    因 `0xC0000409`（栈校验失败）退出。`0x37538` 落在 `TrayIcons::LoadIcon` 的 `call g_createImage`
    之后，图标扩展是崩溃源。
  - 同时发现 `76C390` 的 `ctx` 传参错误：原函数会解引用 `param_1` 并调用虚函数 `+0x28/+0x30`
    取 source class/guid，旧代码却传了栈上的 `&source`。已改为把 detour 收到的游戏真实 `ctx` 原样透传。
  - 图标崩溃根因（第二轮修复）：假类对象只分配了 `0x1180`，而游戏 `4DD420` 会读 `+0x1258`
    起的路径字符串，越界读；同时 `write_call_ex` 注入的调用链栈与 16 字节边界错位，
    `LoadIcon` 里编译器生成的 `movaps [rsp+0x20]` 要求 16 对齐而触发 0xC0000005。
    已把假类扩大到 `0x1500`、填满路径槽，并改用 `volatile` dword 数组逐项读写禁止向量化。
  - 第二轮修复后实测（20:16）仍闪退，但这次**没有**插件内 `0xC0000005`，只有 `Darkest.exe+0xBA01B5`
    的 `mov ecx,2; int 0x29`——即 `fastfail(2)`，栈 cookie 校验失败。崩溃函数是 `6FF590`
    （图标列表函数，入口把 cookie 存进 `[rsp+0x90]`），正是被 hook 的那个函数。
  - **第三轮根因**：`write_call_ex<5>(..., Register::R9)` 的 `MakeNonVolatilePatch(R9)` 生成 `push r9`
    作 prolog，使进入 `HeroLookup` 时 rsp 从 16 对齐错成 8 对齐，破坏了 caller 的栈 cookie。
    反汇编确认 `6FF7F2..6FF84B` 调用点之后**不使用 R9**（tray 类型早存进 rbp），保留它是多余的。
  - **修正过程中的断言**：直接去掉两个 preserve 参数会触发 DKUtil 断言
    `DKU_H: Cannot write_call_ex with empty flags` 并弹窗退出（见截图）。正确做法是用
    `SIMD::XMM6`：SIMD 补丁用 `sub rsp,0x10`（16 的倍数）保存非易失 XMM6，既满足断言又不破坏对齐。
  - 图标扩展已恢复（`tray_icons=1`），支持紧急关闭。
  - **图标不显示的根因（第五轮修复）**：查表 `4DE3E0` 的键是 buff 的 `source_class_id`（`Buff::Instance+0x140`），
    英雄光环复用游戏传入的 RaidDisplay 作 source，实测 hash 恒为 `E62BFD75`。它**会命中** class 注册表
    （RaidDisplay 的 class 对象），旧代码 `if (result) return result` 于是原样返回这个没有
    `+0x1130/+0x1140` 图标句柄的对象，游戏拿到全 0 句柄对 → 不显示图标。日志证据：
    有 8 次 `hero tray lookup called: hash=E62BFD75` 但一次 `tray icon load` 都没有。
    已改为：命中但 source hash 为 `E62BFD75`、或命中对象的图标句柄对全 0 时，也用加载了英雄图标的假类顶替。
- **战斗实测**：buff 施加已由用户确认生效；图标功能刚做第五轮修复，**尚未复测**。请进战斗确认
  tray 是否显示 `heroes\<职业>\ui\...` 的图标、且不闪退。出问题就把 cfg 的 `tray_icons` 设 0。
  日志里 `hero tray intercepted` 说明命中被成功拦截；`tray icon load: ... a=N b=N` 的 a/b 非 0
  说明 `CreateImage` 加载到了图片。
- **未做**：多 Mod 共存、读档恢复战斗、buff 的 source 归属（当前复用游戏传入的 RaidDisplay 作为 source，
  可能显示为怪物来源而非英雄）。
- 仅在上述 SHA1 的 Steam 64 位 exe 上校准过；离线版/更新版会主动拒绝安装。
- 每个参数最多 8 个 id（与游戏一致）；没有实现按存活状态/站位过滤，目标取 Raid 里的整张表。
- 扫描 info 时不判断 Mod 是否在存档里启用（与 `HeroLevelCap` 一致）：只要文件在 `heroes/` 路径下就会被读入。

## 6. 排错

| 日志 | 含义 |
| --- | --- |
| `no .living_... in hero info; game left untouched` | 没扫到参数，插件安全空转 |
| `pattern not found` / `incompatible game version` | exe 版本不符，未装 hook |
| `installed: apply +...` | 校验通过，hook 已装 |
| `hero aura ... applied` | 施加了一次 buff（只记前 16 次） |
| `hero tray lookup called: hash=...` | `4DE3E0` 查表被调用（hash 是 `source_class_id`） |
| `hero tray intercepted` | 查表命中但被拦截换成英雄假类 |
| `tray icon load: ... a=N b=N` | `CreateImage` 结果；a/b 非 0 表示图片加载成功 |
| `Raid::Current reference mismatch` | 布局校验失败，未装 hook |
| `build: hardened ...` | 加固版标识（跳板 4KB + 线程异常兜底 + 分步日志） |
| `worker: start/game root/trampoline ...` | 初始化进行到哪一步，用于定位启动期闪退 |
| `worker C++ exception: ...` / `worker SEH exception: 0x...` | 异常已被兜住，未逃出线程；日志会写明异常码 |

找不到日志时先看 `DDModLoader.log` 里是否加载了 `hero_aura.dll`。

### 启动期闪退的加固（2026-12-05）

他人环境反馈启动即闪退，便于定位做了以下加固：

- 跳板明确按 4KB 分配并记录capacity/free：DKUtil 分配不足会 `FATAL` → 弹框 +
  `TerminateProcess`，这是无日志闪退的常见原因；
- 工作线程加两层异常兜底（C++ `try/catch` + SEH `__except`），异常不再逃出线程触发
  `std::terminate` / `fastfail`；
- 每个初始化阶段写日志，下次闪退可直接从日志末尾看出停在哪一步；
- 若日志停在 `worker: start` 之后而没有任何 `installed:`，把日志末尾几行反馈即可定位。

### 非 ASCII 路径的 Unicode 窄化（2026-12-05）

玩家反馈日志出现 `worker C++ exception: No mapping for the Unicode character exists in
the target multi-byte code page.`（Windows 错误码 1113），光环失效但不闪退。

根因：`std::filesystem::path::string()` 走系统 ACP 代码页。玩家路径只要有一段含
ACP 无法表示的字符（中文用户名、中文安装目录、日文 MOD 名），递归扫描 info 时
`HasHeroesComponent` / `filename().string()` 就会抛 `filesystem_error`，整个规则扫描中断。

修法：路径组件比较一律宽字符，职业 id 与日志路径统一转 UTF-8（`Utf8Path.h`），
cfg 也改为按宽路径打开。`HeroLevelCap` 有同样的模式，一并修复。
离线单测新增含中文/日文字符的临时路径扫描用例。

### 多 MOD 覆盖导致光环失效（2026-12-06）

玩家日志出现 `hero aura from info: class=crusader friendly=1 hostile=1` 但紧接着
`hero info scan: 282 classes, 0 with aura params`，随后 `game left untouched`——
扫到了光环却一个 hook 都没装。

根因不是"空规则覆盖"，而是**扫描顺序错了**：旧代码按目录名字典序扫
`本体 -> workshop -> mods`，与游戏的 mod 加载顺序无关。游戏真实语义是
**下面的覆盖上面的**（applied 列表索引大 = 后加载 = 覆盖先加载，同 id 文件级
last-wins）。字典序把顺序搞反，一个游戏里先加载的无光环文件盖掉了 mod 的光环。
玩家还反馈日志里 `withAura=0` 后 `game left untouched`，是因为旧代码在这时直接 return、
一个 hook 都不装，连读档后重扫的机会都没有。

修法（自包含，不依赖 DDCore.dll）：
- `ModOrder.cpp` 用特征码从 exe 定位 `UserServices` / `AppliedUgcVector`
  （基准 rva `118DFE8` / `2A6D8C0`），照加载器 P3 探针验证过的布局读出当前
  存档的 `applied_ugcs_1_0`，解析成有序的 mod 目录列表；全程 SEH + 键名校验，
  结构变了就读不到、不硬猜。
- `LoadRulesOrdered` 按此顺序扫描：本体 heroes 最先（最底层），mod 按 applied
  顺序，文件级 last-wins —— 下面的覆盖上面的。
- 启动期还没有存档 mod 列表，仍用字典序兜底扫描；**即使兜底扫到 0 个光环也照装
  hook**，进存档后 detour 检测到 applied 列表签名变化就用 `LoadRulesOrdered` 重扫。
- 单测模拟两个 mod 的光环，正序/反序分别断言后加载者胜出。

验证日志（新）：`ModOrder: N enabled mods`、`rules refreshed by mod load order:
N mods, M classes, K with aura`。若看不到这两行，说明特征码没命中或读表失败，
会保留启动期兜底规则并打 WARN。
