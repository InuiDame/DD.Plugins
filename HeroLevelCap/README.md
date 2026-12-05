# HeroLevelCap（按职业设置英雄等级上限）

`DD.Plugins` 中的 C++ DLL 插件，通过加载器注入游戏，在英雄职业的 `*.info.darkest` 里新增一行
`level_cap:` 块来设置该职业的 resolve level 上限。**不写这一行时保持原版 6 级上限。**

---

## 1. 用法

在你自己的数据 MOD 里，给需要改上限的职业文件加一行真实块（和 DDShield 的 `shield:`、
dd_immune 的 `immune:` 同款，不需要 `//` 注释）：

```
level_cap: .max 10
resistances: ...
combat_skill: ...
```

- 文件位置：`<你的MOD>\heroes\<职业名>\<职业名>.info.darkest`
- 职业名取文件所在目录名（与文件名一致），大小写不敏感。
- 也支持裸数字写法：`level_cap: 10`；`.cap 10` 等价于 `.max 10`。
- 取值范围 1–20，超出范围或非法值会写 WARN 并忽略该行。
- 同一文件里多行按先后顺序覆盖，最后一行生效；同一职业在多个根出现时按
  **游戏本体 < 创意工坊 < 本地 MOD** 的优先级覆盖。
- 游戏解析器只要求「标识符后面是冒号」，`level_cap:` 是合法块，游戏自身不认识会忽略，
  **不会截断**后面的 `resistances:` / `combat_skill:` 等块。
- 没有写 `level_cap:` 的职业一律按 6 级上限处理。
- 完整示例见 [`example/example.info.darkest`](example/example.info.darkest)。

改动 `.info.darkest` 或 DLL 后需要重启游戏。

---

## 2. 等级图标注意事项（重要）

提高上限后，**游戏原本只为 0–6 级准备了 resolve level 等级图标**。如果你允许英雄升到 7 级以上，
需要在下面的目录放置对应等级的图标，否则等级条会显示缺图/错误图标：

```
%Steam%\steamapps\common\DarkestDungeon\shared\resolve_level_bar\
```

| 文件 | 用途 |
| --- | --- |
| `resolve_level_bar_number_background_lvl<N>.png` | 等级数字底板（原版 lvl0–lvl6，64×64） |
| `resolve_level_bar_number_background_glow_lvl<N>.png` | 底板高亮（原版 lvl0–lvl6，64×64） |

`<N>` 是**阿拉伯数字的等级**，例如 7 级就是 `resolve_level_bar_number_background_lvl7.png`
与 `resolve_level_bar_number_background_glow_lvl7.png`。原版还有一张通用的
`resolve_level_bar_number_afflicted_background.png`（77×77），它不是按等级分的，不用复制多份。

`mod/game/shared/resolve_level_bar/` 里已经带了一套 **7–10 级** 图，由
`tools/gen_level_icons.py` 按原版规律生成：以原版 `lvl6` 为模板，只替换中心宝石的色相
（金色外框原样保留），延续原版「橙→红→紫」之后的顺序：

| 等级 | 颜色 | 宝石 HSV |
| --- | --- | --- |
| 7 | 紫 | hue 285 / S 1.00 / L 0.30 |
| 8 | 青 | hue 190 / S 1.00 / L 0.30 |
| 9 | 品红 | hue 325 / S 1.00 / L 0.30 |
| 10 | 冷白 | hue 210 / S 0.12 / L 0.90 |

要更高等级就改脚本里的 `RAMP` 再跑一次：

```
python tools/gen_level_icons.py --game "<游戏根目录>" --out mod/game/shared/resolve_level_bar --from 7 --to 12
```

glow 图沿用原版 4/5/6 级的做法（全透明 64×64），高段不需要额外高亮图。

> **已处理 [静态+代码]**：`UI::CampaignAssets::Load`（RVA `7BB9B0`）加载这两组图标的循环
> 原本是 `inc ebx; cmp ebx,7`（RVA `7BDF6C`），只会加载 `lvl0`–`lvl6`。**仅仅把 `lvl7.png`
> 放进目录不会让游戏加载它**。本插件会把这个边界改成 11，加载当前预装的
> `lvl0`–`lvl10`（生成器可扩到更高等级，边界随之调整）。**边界只覆盖真实存在的图**，
> 不向资源管理器请求 lvl11+ 那些不存在的资源——这在玩家调大 `max_resource_entries`
> 装大量 MOD 时是崩溃诱因之一（见 4.4）。日志出现
> `icon loop +7BDF6C (bound=11, writeback=true)` 才说明这个补丁装上了。

把 PNG 放进目录后需要重启游戏才会重新加载资源。

---

## 3. 构建、部署与离线测试

在 `DD.Plugins` 根目录（需要 `DKUtilPath` 指向 DKUtil）：

```bash
export DKUtilPath="D:/WorkSpace/DKUtil"
cd D:/workplace/DD.Plugins

xmake f -p windows -a x64 -m releasedbg -y
xmake build hero_level_cap
xmake build hero_level_cap_test
build/windows/x64/releasedbg/hero_level_cap_test.exe
```

产物：`build/windows/x64/releasedbg/hero_level_cap.dll`。

部署（游戏必须已关闭；三个条件同时成立才会复制 DLL 和 `project.xml`）：

```bash
export DDPath="D:/Program Files (x86)/Steam/steamapps/common/DarkestDungeon"
export DD_DEPLOY=1
xmake build hero_level_cap
```

目标：`<游戏根目录>\mods\HeroLevelCap\`，包含 `hero_level_cap.dll` 与 `project.xml`。
`project.xml` 只在不存在时生成，不会覆盖玩家改过的内容。装好后需要在加载器配置工具里
勾选 `Hero Level Cap` 这个 MOD，并重启游戏。

日志：`<游戏根目录>\DDModLoader\log\hero_level_cap.log`。

---

## 4. 逆向基准与实现

基准：`_windows/win64/Darkest.exe`，SHA1 `9db2d73b89aa034e2055df65a139403e18df641f`，
ImageBase `0x140000000`。以下为 RVA，**离线版不同，靠特征码定位并校验**。

| RVA | 作用 |
| --- | --- |
| `46E920` | 读取 `campaign/roster/roster.variables.json` 的 `resolve_level_thresholds` |
| `118E0B8` | 指针 → `std::vector<uint32>` 阈值表（原版 `[0,2,8,14,24,36,48]`）|
| `5D8B70` | `Actor::GetResolveLevel()`，英雄虚表槽 `0x168`；XP 在 `Actor+0x1328`（`GetResolveLevel` 的 self 已是 `Hero+8`） |
| `587764` | `Roster::System::OnRaidFinish` 里把 XP 截断到阈值表最后一项（48）的 `cmp` + `cmovb` |
| `587784` | 同一函数里 `cmp edi,esi; je 58792C`，按整数等级是否变化决定是否刷新技能/等级条；本插件把 `je` 改成 NOP |
| `5D4950` | `RefreshSkills`，按 `GetResolveLevel()` 解锁技能；升级刷新时调用，幂等 |
| `6AF7F0` | **名册卡片**。`6AFC7B` 起自己读阈值表算等级：`count=(end-begin)/4`，`level=max{i | xp>=thr[i]}`，`i<count` |
| `6AFCE4` | 名册底图下标：`lea edx,[rbx-1]; shl rdx,4; add rdx,[2B8DC60]`，按 `level-1` 取 `rosterelement_res%d` |
| `62DB90` | 名册卡片资产构建；`62EFD3` 拼 `campaign/town/roster/rosterelement_res%d.png` |
| `62F01B` | 该资产的加载循环 `inc ebx; cmp ebx,7; jl`，本插件改成 `cmp ebx,21` |
| `7BB9B0` | `UI::CampaignAssets::Load`，加载等级徽章贴图 |
| `7BDF6C` | 图标加载循环的 `inc ebx; cmp ebx,7`，本插件改成 `cmp ebx,11`（lvl0–lvl10） |
| `4D6340` / `4D642A` | 加权随机选择（遭遇/掉落表），按 `min<=level<=max` 过滤；`max_level=6` 时 7 级英雄无匹配 entry 导致 `entries[-1]` 越界。本插件把上界 `ja` 改成 NOP，并在入口 detour 里压级 + 空候选兜底 |

注：`Actor+0x137C` 不是等级字段（实测自定义职业该值为 37），不要据此找缓存等级；
存档里也没有独立的 `resolveLevel`，等级完全由 XP 实时算出。

做法：

1. 插件启动扫描 `.info.darkest`，建立「职业 → 上限」表；没有任何高于 6 的值时不碰游戏。
2. 用唯一特征码定位 `5D8B70`（入口偷 6 字节，正好两条完整指令）与 XP 截断指令，校验偷取字节、截断字节、
   `Hero` 虚表槽 0x168 指向同一函数、运行时阈值表可读——**任一项不符就一个字节都不写**。
3. 在 `GetResolveLevel` 入口打 detour：按 `Hero+0x1320` → `ActorClass+8`（内嵌 `char[0x40]`）
   取职业 id，查表得到上限；阈值表按最后一段步长（原版 12）向后扩展，用同样的插值公式算等级，
   超过该职业上限就截断。
4. **不 patch** `OnRaidFinish` 的 XP 截断（保留原生 `cmovb`）。游戏自己把 XP 封顶到阈值表
   最后一项（数据已补到 8 项、末项 60），满级后经验自然停止增长；这也是唯一安全的封顶方式。
5. 把 `OnRaidFinish` 的等级变化判断 `je`（`587786`）改成 NOP。否则 XP 早已超过新门槛的英雄
   在加经验前后都返回同一上限值，游戏误判"等级没变"，跳过技能解锁与等级条刷新（详见第 5 节）。
6. 用 MOD 数据覆盖 `campaign/roster/roster.variables.json`，把 `resolve_level_thresholds`
   从 7 项改成 8 项（末尾补 `60`）。**这是名册能显示 7 级的唯一正解**，原因见下一节。
7. 把名册底图加载循环（`62F01B`）的边界也从 7 放宽到 21。名册底图是**按 `level-1` 下标**
   从 20 项容器里取用的（`6AFCE4`），容器只有 6 项时 7 级会越界读，必须同步放宽；
   `campaign/town/roster/rosterelement_res7..20.png` 由 `res6.png` 复制补齐（缺文件只会报占位图）。
8. detour **只读不写**：按职业上限截断返回的等级；XP 封顶完全交给游戏原生 clamp（见第 4 条）。
   **插件运行时不写任何游戏对象或容器内存**。
9. 对加权随机选择函数（`4D6340`）做加固：把上界过滤 `ja no_match`（`4D642A`）改成 NOP；
   在入口 detour 里把查询等级临时压到原版上限 6（调用后恢复），并先只读探测候选数/
   命中数。若探测发现候选为空，就在 detour 内换用有候选的类别/hash，或退而返回静态
   零 entry，绝不把空候选交给原函数去取 `entries[-1]`。
   **不写任何游戏代码尾部、不分配代码 cave**——上一版尾部 cave 会触发 `unknown` 模块
   BEX64 崩溃，已撤销。7 级英雄若保留原版 `max_level<=6` 过滤，会没有任何 entry 入选；
   6 级及以下行为不变。详见 4.4。

### 4.1 为什么必须改数据表，而不是改函数

名册卡片（`6AF7F0`）在 `6AFC7B` 处**自己遍历阈值表**算等级：

```
6afc7b  mov rax, [118E0B8]      ; 阈值 vector 对象
6afc82  mov r8,  [rax]          ; begin
6afc89  sub rdx, r8
6afc8c  sar rdx, 2              ; count = 项数（原版 7）
6afca8  cmp r9d, [r8+rax*4]     ; xp vs thresholds[i]
6afcb7  jb  6afca6              ; i < count 就继续
```

循环上界就是**表的项数**，`level` 最大只能是 `count-1 = 6`。所以只 detour `GetResolveLevel`
永远改不到名册数字——这就是前面几轮「函数返回 7、面板显示 6」的根本原因。
把表本身变成 8 项后，所有读表路径（名册、面板、技能）自然都会算到 7。

数据文件放在 `mod/<mod>/campaign/roster/roster.variables.json`，部署时由构建钩子复制到
`mods/HeroLevelCap/campaign/roster/`，并把 `project.xml` 的 `ModDataPath` 改写成实际部署目录
（游戏会解析这个字段，留空可能导致数据/本地化不被加载）；MOD 需在游戏内启用。

### 4.2 曾经的开发期闪退（勿重犯）

早期尝试过「直接改游戏内存里的阈值 vector」：写 `end[0]` 并前移 `end`，依赖
「`vec+0x10` 是容量末尾」这个假设；假设不成立就是越界写堆，日志停在
`live threshold vector extended` 之后十几秒硬崩。已改为数据覆盖（第 4.1 节），
**运行时绝不改游戏自己的容器**。改代码只在安装阶段用 `WriteData` 打补丁。

另一次是 detour 里的 XP 回写：`GetResolveLevel` 会被通用 thunk（`4849C0`：
`mov rax,[rcx]; call [rax+0x168]`）调用，传入的 `this` 不保证是 Hero——敌人、随从同样
继承 `Actor` 并实现这个虚函数，虚表槽 `0x168` 对它们全部指向同一函数。曾经以为
"槽位对得上就能安全写 `Hero+0x1328`"，实际上区分不了对象类型，往非英雄对象写 4 字节
就是越界写堆，症状是读档/进城时随机闪退。**已彻底移除该回写**，detour 现在只读不写。

计数器与日志：detour 每次进入都 `+1`，前若干条命中写日志；被截断的命中单独计数。

### 4.3 上限如何落地：只读等级 + 原生 XP clamp

阈值表本身是全局一张，但上限仍按职业区分，靠两步配合，**运行时不写游戏内存**：

1. `GetResolveLevel` 的 detour 按职业上限截断返回的等级（技能解锁、详情面板走这条）；
2. 数据表把 `resolve_level_thresholds` 从 7 项补到 8 项（末尾 `60`）。游戏原生的
   `OnRaidFinish` clamp 会把 XP 封顶到表最后一项，名册卡片自算逻辑读到的 XP 与表都支持到 7 级，
   三者因此一致；满级后 XP 停在表末项，不再增长。

**不 patch XP clamp、不回写 XP**：一旦把 `cmovb` 改成直通，XP 会无限增长，就只能靠
detour 写对象内存来封顶，而那正是上面说的堆破坏闪退。

**满级后经验不再增长**，与原版机制一致：原版封顶 48（7 项表末项），这里封顶 60（8 项表末项）。

遗留的显示差异：工具提示里的经验上限显示的是**表的最后一项**，所以 6 级职业满级会显示
`48/60` 而不是 `48/48`。要支持更高上限就把 `mod/campaign/roster/roster.variables.json`
继续补项（每级 +12），表长决定 UI 能算到的最大等级。


### 4.4 玩家报告的"加载闪退"与 loader lock 教训

玩家多次报告"加载闪退"，根因与教训记录如下，避免重犯：

1. **第一次（真·DLL bug）**：`DllMain` 里的开发期死循环
   `#ifndef NDEBUG while(!IsDebuggerPresent()) Sleep(100);`。
   `releasedbg` 构建没定义 `NDEBUG`，循环被编进发布 DLL；玩家机器无调试器时
   `LoadLibraryW` 永久阻塞，加载器日志停在"强制加载前置 DLL -> hero_level_cap.dll"。
   已删除该循环（提交 `132c8b5`）。其他预装插件的同类循环在正式构建里被裁掉，不受影响。

2. **第二次（资源数 + loader lock 叠加）**：玩家为装更多 MOD，把
   `shared/resource_manager.setup` 的 `max_resource_entries` 从默认 **2097152** 调大。
   现象是"单独调大不崩、单独装 DLL 不崩、两者叠加才崩"。根因是本插件此前在
   `DllMain`（持有 loader lock）里做重活：`LoadRules` 用 `recursive_directory_iterator`
   递归扫描整个 `mods/` + `workshop/` 目录读 info。装很多 MOD 的玩家目录巨大，
   扫描长时间霸占 loader lock，与游戏启动期的资源加载线程（同样要加载 DLL）冲突而崩溃。
   默认配置下 MOD 少、扫描快，所以不触发——这正是"叠加才崩"的原因。

   **修复**：`DllMain` 只保留 `Logger::Init` / `DisableThreadLibraryCalls` / `CreateThread`，
   把 `LoadRules`、`AllocTrampoline`、`Install`（文件扫描 + 代码补丁）全部移到工作线程，
   DllMain 返回后（loader lock 已释放）才执行。同时把等级图标加载边界从写死的 21
   收到实际预装范围 11（`lvl0..lvl10`），不再向资源管理器请求 lvl11..20 那些不存在的图。

   **现在 DLL 不依赖 `max_resource_entries` 的具体数值**，`resource_manager.setup`
   可以按需调大以装更多 MOD。

3. **第三次（7 级进地牢必崩）**：玩家升到 7 级后进地牢/开门即闪退。Windows 事件日志：
   `0xC0000005`，错误模块 **Darkest.exe**，偏移 `0x4D6501`。
   根因是游戏自身的加权随机选择函数（`4D6340`，遭遇/掉落表 `entries`/`chances`）：
   它按 `level` 过滤 entry（`min_level <= level <= max_level`），而原版所有 entry 的
   `max_level=6`。英雄 7 级时全部 entry 被跳过，`entries` 为空，函数末尾仍取
   `entries[size-1]` = `entries[-1]`，越界读崩溃。
   **首轮修复**：把等级上界判断 `4D642A` 的 `ja no_match`（`77 05`）改成 2 个 NOP，
   只保留 `min_level` 下界过滤。玩家实测仍崩在 `4D6501`，说明仅放宽上界不够——
   候选数组为空还有别的触发条件（类别/hash 不匹配等）。
   **第二轮（已撤销）**：曾在 `4D64F4` 放代码 cave 做空候选兜底，结果玩家出现
   BEX64、`unknown` 模块、异常地址落在 cave 基址，属于新的执行页问题，故彻底移除。
   **当前方案**：在 `4D6340` 入口 detour 临时把 `query+0x48` 的等级压到 6，记录
   前 12 次调用的候选数/命中数；若候选为空，在 detour 内换用有候选的类别/hash
   （记 `loot select fallback`），实在没有就返回静态零 entry，从入口保证原函数
   不会拿到空候选。日志出现 `loot level-filter +4D642A (writeback=true)`、
   `loot select +4D6340 (detour=true)` 表示补丁装上。
   Windows 事件日志是定位此类崩溃的关键：错误模块与异常码能区分是游戏边界 bug
   还是外部代码页问题。

判断方法：`app.log` 能写出几十行说明 DLL 早已加载成功（DLL 在写第一行日志前就注入），
所以"日志停在第 35 行"不是加载器死循环，而是游戏自身初始化/资源加载阶段的问题。
真正定位要看 Windows 事件查看器的异常模块与异常码。

---

## 5. 排错：拿到经验但没升级

先看日志 `<游戏根目录>\DDModLoader\log\hero_level_cap.log`：

- 出现 `installed: ... loot level-filter +4D642A (writeback=true), loot select +4D6340 (detour=true)`
  表示遭遇表加固装上；缺它则 7 级英雄进地牢仍可能崩（`0xC0000005`，Darkest.exe `4D6501`）。
  `loot select: ... entries=N matches=M` 记录候选/命中数；`matches=0` 会触发
  `loot select fallback: cat=... -> ...` 或 `using dummy entry`，可直接看出为何空表。
- 出现 `installed: ... XP clamp NATIVE ... (untouched)` 表示 XP 封顶由游戏原生完成，插件没有 patch 它；
  三处 `writeback=true`（icon / roster / level-change）才说明对应补丁写进去了。
- `level cap from info: class=xxx cap=7` 表示 info 块被读到了；没有这行说明文件位置/职业名不对。
- `XP above vanilla: class=xxx xp=50 ... intLevel=6` 是关键证据：XP 已经超过原版 48，补丁生效。

**等级是浮点数，但游戏用整数部分判断是否升级**（`cvttss2si`）。按原版最后一段步长 12 外推，
阈值表变成 `[0,2,8,14,24,36,48,60,72,...]`，所以：

| XP | 计算出的等级 | 是否升到 7 级 |
| --- | --- | --- |
| 48 | 6.00 | 否 |
| 50–59 | 6.17–6.92 | 否（整数部分仍是 6） |
| 60 | 7.00 | 是 |

也就是说，从满级 6 的 48 XP 开始，**一次任务只加几点 XP 不会立刻升级**，需要累计到 60 才跳 7 级。
这是阈值外推的直接结果，不是补丁失效。插件已经通过 MOD 数据覆盖把表补到 8 项（末尾 60），
想再放宽就把 `mod/campaign/roster/roster.variables.json` 继续补项后重新部署。

另外，加载器是在 `DllMain` 之后才解析阈值表，所以插件第一次调用时才读取运行中的阈值表；
日志里的 `live thresholds loaded: 8 entries, last=60` 表示读到了 MOD 覆盖后的 8 项表
（若仍是 `7 entries, last=48`，说明 `mods/HeroLevelCap/campaign/roster/roster.variables.json`
没有被游戏加载，检查 MOD 是否启用、路径是否被别的 MOD 覆盖）。

**如果 `GetResolveLevel` 已经返回 7，但英雄面板仍显示 6**：先确认阈值表项数。
名册数字是**文本元素**（`resolve_level_bar.layout.darkest` 里 `.number_offset 30 31`），
由 `6AF7F0` 自己查表算出，不经过 `GetResolveLevel`；徽章底色才是贴图
（`resolve_level_bar_number_background_lvl<N>.png`，原版只加载 `lvl0`–`lvl6`，
需要插件的图标循环补丁）。两项都要到位：表要够长（见 4.1）、贴图循环要放宽（见第 2 节）。
`Hero+0x137C` 不是等级字段（实测自定义职业该值为 37），不要在那里找等级。

**XP 早已超过上限却一直不升级（真正的根因）**：`Roster::System::OnRaidFinish`（`586730`）
在加经验前后各调用一次 `GetResolveLevel`（`587730` / `587779`），用
`587784 cmp edi,esi; je 58792C` 比较**整数等级是否变化**；只有变化时才执行升级刷新
（`5D4950` 技能解锁、`HeroLogItem`、等级条更新）。如果英雄在装上插件时 XP 就已经超过
7 级门槛（外推值 60），两次调用都返回 `7`、整数相同，游戏会判定"等级没变"而跳过整个
刷新流程——于是技能不解锁、等级条不更新，看起来完全没生效，即使 detour 明明返回 7。

插件现在把 `587786` 的 `je` 改成 6 个 NOP，让升级刷新**每次任务结束都执行**；
`RefreshSkills` 与日志写入是幂等的，重复执行没有副作用。日志里会出现
`level-change +587786 (writeback=true)` 表示这条补丁也装上了。这是 XP 已经溢出后
"补触发"升级所必需的；从 1 级正常练上来的英雄没有这个问题，但多执行一次刷新也无害。

**经验溢出**：游戏内部用 `int32` 做 XP 加法，异常存档里的超大 XP 可能回绕成负数。
插件把 `xp > 1,000,000` 视为异常值，直接按职业上限返回，不再参与插值。
正常游玩不会碰到这个分支。升级判断点还做了保护：即使 XP 异常，刷新流程也只会
重复写同样的等级，不会因回绕产生负数等级。

**名册卡片的等级数字不跟着变（最关键的一条）**：名册卡片、部分 UI 显示等级时
**不调用 `Actor::GetResolveLevel`**，而是直接读 `resolve_level_thresholds` 这张
`std::vector<uint32>` 自己算。实测证据：日志里的调用者清单完全没有名册渲染相关的地址，
而 Hero 对象的内存扫描里也找不到值为 6 的等级字段（唯一像等级的是 `hero+0x1318 = 7`，
那是已经算好的等级缓存，但它由别的路径写入）。

所以必须让**数据表本身**变长，而不是改函数、更不是运行时改内存里的 vector（后者会导致堆损坏闪退）。
安装器把 `campaign/roster/roster.variables.json` 的 `resolve_level_thresholds` 从 7 项补到 8 项
（末尾 `60`），游戏自己的解析器建表，所有读表路径（名册、面板、技能）自然都会算到 7 级。
日志 `live thresholds loaded: 8 entries, last=60` 表示数据表已生效；若仍是
`7 entries, last=48`，说明数据文件没被读到（检查 MOD 启用状态 / 安装器是否覆盖）。

默认 6 级职业的 XP 同样会被原生 clamp 封顶到表末项 60，工具提示显示 `48/60` 而非 `48/48`；
但等级始终按职业上限截断为 6，行为与原版一致。

**7 级以上的称号文本**：游戏只有 `str_resolve_0..6`，7 级会显示成 `[<str_resolve_7>]`。
插件在 `mods/HeroLevelCap/localization/` 放了一份 `str_resolve_7..26` 的补充表（中英各一份）。
**注意**：这要求 `HeroLevelCap` 在游戏内被当作已启用 MOD 加载；如果只在加载器里注入 DLL
而没有在存档的 MOD 列表里启用它，这份本地化不会被读，称号仍显示占位符（不影响等级本身）。

---

## 6. 验证层级与限制

- 本次完成的是**离线单测**（info 解析、阈值扩展、等级计算），以及 AOB 特征码在原版 exe 上的唯一性校验。
- **尚未做加载自检与实机验收**：没有在游戏进程里验证 detour 命中、职业 id 读取、
  升级到 7 级以上、以及其他插件共存。不要把它当成已实机验证的功能。
- 仅适配上述 SHA1 的 Steam 版 exe；游戏更新后校验会主动拒绝安装。
- 等级图标循环已 patch 到加载 `lvl0`–`lvl10`（与预装图一致）；开放更高等级需补图并把边界一并调大。
- 覆盖的是 `Roster::System::OnRaidFinish` 的 XP 路径；其他直接改写 XP 的途径（存档编辑器等）不受本插件限制。
- 与同样 hook `5D8B70` 或改 `587764` 附近的插件冲突；当前 `knowledge/dd1/hooks.md` 清单中没有。

### 启动期闪退的加固（2026-12-05）

他人环境反馈启动即闪退，便于定位做了以下加固：

- 跳板从 64B 提到 4KB：两个 detour 各约 25B，64B 余量太小；DKUtil 分配不足会
  `FATAL` → 弹框 + `TerminateProcess`，这是无日志闪退的常见原因；
- 工作线程加两层异常兜底（C++ `try/catch` + SEH `__except`），异常不再逃出线程触发
  `std::terminate` / `fastfail`；
- 每个初始化阶段写日志，下次闪退可直接从日志末尾看出停在哪一步；
- 日志出现 `build: hardened ...` 表示跑的是加固版；若停在 `worker: installing hooks`
  而没有任何 `installed:`，把日志末尾几行反馈即可定位。

### 非 ASCII 路径的 Unicode 窄化（2026-12-05）

`std::filesystem::path::string()` 走系统 ACP 代码页。玩家路径含中文/日文等字符时，
递归扫描 info 会抛 `filesystem_error`（`No mapping for the Unicode character exists
in the target multi-byte code page.`，错误码 1113），等级上限规则全部丢失（日志里
表现为主线程异常兜底告警，不闪退）。已改为宽字符比较路径组件、UTF-8 存职业 id
与日志路径（`Utf8Path.h`），离线单测新增非 ASCII 路径扫描用例。

## 7. 回退

删除数据 MOD 里的 `level_cap:` 行并重启游戏即可恢复 6 级上限；不需要删 DLL。
临时禁用 DLL：在 `<游戏根目录>\DDModLoader\cfg\DDModLoader.cfg` 中把对应 DLL 行改成 `0|路径`。
要完全卸载，删除 `<游戏根目录>\mods\HeroLevelCap\` 整个目录。

**本体数据文件也被改过（部署时写入，均带 `.bak` 备份）**：

| 文件 | 改动 | 备份 |
| --- | --- | --- |
| `campaign\roster\roster.variables.json` | `resolve_level_thresholds` 补一项 `60`（7→8 项） | `roster.variables.json.vanilla.bak` |
| `localization\miscellaneous.string_table.xml` | english / schinese 块内补 `str_resolve_7..20` | `miscellaneous.string_table.xml.hlc.bak` |
| `campaign\town\roster\rosterelement_res7..20.png` | 由 `res6.png` 复制（名册底图，按等级取用） | 删除即可，原版只到 `res6` |

改本体而不只靠 MOD 数据覆盖，是因为**本地 MOD 的数据只有在该 MOD 于游戏内启用后才会挂载**：
实测未启用时日志一直是 `live thresholds loaded: 7 entries`、tooltip 显示 `748/48`、称号仍是
`{str_resolve_7}` 占位符。把 `mods\HeroLevelCap` 在游戏 Mod 列表里勾选启用也能达到同样效果，
此时本体那两个文件可以用 `.bak` 还原（两边内容一致，谁生效都行）。

