# LevelUpBuff（英雄升级附加自定义 buff）

`DD.Plugins` 中的 C++ DLL 插件，通过加载器注入游戏。原版英雄升级只会提高抗性数值，
本插件在英雄职业的 `*.info.darkest` 里新增一个 `level_up_buff:` 块，让英雄在 resolve level
提升时附加你自定义的 buff。**不写这一行时完全保持原版行为。**

---

## 1. 用法

### 1.1 定义 buff

在你的数据 MOD 里按原版方式定义 buff（`shared/buffs/*.buffs.json`）：

```json
{
  "buffs": [
    {
      "id": "crusader_zeal",
      "stat_type": "combat_stat_add",
      "stat_sub_type": "damage_low",
      "amount": 0.1,
      "duration": -1,
      "duration_type": "till_removed",
      "source": "town_event",
      "rule_type": "always",
      "force_positive": true
    }
  ]
}
```

插件在调用游戏自己的加 buff 函数时会把 `duration` 固定为 `-1`（永久）、把来源写成 info 里
`.source` 指定的 Buff::Source（用 effect 同款 `bsrc_xxx` 名字），所以 buff 定义里的
`duration` / `source` 以 info 为准；其它字段（stat_type / amount / rule 等）来自 buff 定义。
完整示例见 [`example/`](example/)。

### 1.2 在职业 info 里引用

给需要改的职业文件顶层加一行真实块（和 `level_cap:` / `immune:` / `shield:` 同款，不需要 `//`）：

```
level_up_buff: .id "crusader_zeal" .level 2 .level 4 .source bsrc_town_event .sourcedata 0 .stack false
resistances: ...
combat_skill: ...
```

- 文件位置：`<你的MOD>/heroes/<职业名>/<职业名>.info.darkest`
- 职业名取文件所在目录名，大小写不敏感。
- 游戏解析器只要求「标识符后面是冒号」，`level_up_buff:` 是合法块，游戏自身不认识会忽略，
  **不会截断**后面的 `resistances:` / `combat_skill:` 等块；DLL 读的是原始文本。

参数：

| 参数 | 说明 |
| --- | --- |
| `.id <name> [name2 ...]` | 必须。buff id，指向 `*.buffs.json` 里的定义。一个 `.id` 后可跟多个 id，它们共用同一组选项；也支持裸写 `level_up_buff: my_buff`。 |
| `.level <N>` | 可选，可重复，范围 1–20。**精确匹配**到达的 resolve level：`.level 6` 只在 6 级触发，7 级要另写 `.level 7`；不写则每次升级都加。 |
| `.source <bsrc_name>` | 可选，用 effect 里 `.buff_source_type` 同款的实际枚举名，如 `bsrc_town_event`（前缀可省略、大小写不敏感）。默认 `bsrc_town_event`：进存档、回城不清。想显示在 buff 栏可用 `bsrc_town`，但回城会被清掉。纯数字 0–33 仍兼容，但推荐写名字。 |
| `.sourcedata <N>` | 可选整数，默认 0。 |
| `.stack true/false` | 可选，必须显式写 `true` 或 `false`。默认 `false`：按 id 去重（英雄身上已有就跳过）；`true` 则每次符合等级都会叠加一条。 |

**多个等级要加不同 buff**：每种 buff 单独写一行，各自带自己的 `.level`：

```
level_up_buff: .id "buff_for_lv2" .level 2
level_up_buff: .id "buff_for_lv4" .level 4 .source bsrc_town
level_up_buff: .id "always_buff" .stack false
```

**一个等级加多个 buff**：写多行、`.level` 用同一个数字即可；每条规则各挂各的 buff：

```
level_up_buff: .id "lv2_atk" .level 2
level_up_buff: .id "lv2_hp"  .level 2 .source bsrc_town_event
level_up_buff: .id "lv2_res" .level 2 .stack false
```

也可以一行写多条规则（遇到下一个 `.id` 就收束上一条），或一个 `.id` 接多个 buff：

```
level_up_buff: .id "low" .level 2 .id "high" .level 4
level_up_buff: .id "lv2_a" "lv2_b" "lv2_c" .level 2
```

**同一个 id 要加两份**：直接写两遍即可，不用再定义新 id。同一次升级里命中多条同 id 规则时，
插件会跳过按 id 去重，让游戏真的挂上多份（游戏自己的 `AddBuff` 不按 id 去重）：

```
level_up_buff: .id "crusader_zeal" .level 2
level_up_buff: .id "crusader_zeal" .level 2
level_up_buff: .id "crusader_zeal" "crusader_zeal" .level 4
```

- 同一文件里 id 每出现一次就追加一条规则，**同 id 写两遍 = 加两份**。
- 同一职业在多个根出现时按 **游戏本体 < 创意工坊 < 本地 MOD** 的优先级覆盖：高优先级根里
  出现过的 id 会替换掉低优先级根的同 id 规则（同一根内部的重复仍然保留）。
- 未知 token / 越界数值会写 WARN 并忽略整行。
- 改动 `.info.darkest`、buff JSON 或 DLL 后需要重启游戏。

### 1.3 source 怎么选

来源决定 buff 是否进存档、回城是否被清（见 `knowledge/dd1/combat.md` 的 `Buff::Source` 表）：

| .source 写法 | 索引 | 进存档 | 回城清 | buff 栏可见 |
| --- | --- | --- | --- | --- |
| `bsrc_town_event`（默认） | 22 | 是 | 否 | 否 |
| `bsrc_district` | 26 | 是 | 否 | 否 |
| `bsrc_vampire` | 23 | 是 | 否 | 否 |
| `bsrc_town` | 10 | 是 | 是 | 是 |

完整的 34 个合法名字见 `src/Rules.cpp` 的 `kSourceNames`（与游戏 effect 的
`.buff_source_type` 一致）；写错名字会 WARN 并忽略整行。默认 `bsrc_town_event` 的目标是
「永久生效、不闪退、不回城消失」。要让玩家在状态栏看到图标，用 `bsrc_town`，但要接受
回城后 buff 会被游戏清掉。

> **注意事项**：建议 `.source` 只使用 `bsrc_district`、`bsrc_town_event`、`bsrc_vampire`
> 这三种**不会消失的源**——它们进存档、回城不会被清除，buff 一旦挂上就一直保留。
> 不要用 `bsrc_town` 这类回城会清的源，否则玩家一回城 buff 就消失，要等下一次技能刷新才会补回。

---

## 2. 构建、部署与离线测试

```bash
source D:/workplace/DD.ModLoader/tools/env.sh
cd D:/workplace/DD.Plugins

# 只构建，不部署
# 注意：本机 DDPath 常驻用户级环境变量，本插件的 xmake.lua 只在 DD_DEPLOY=1 时才
# 允许写游戏目录；普通构建即使 DDPath 存在也不会部署。
env -u DD_DEPLOY xmake f -P . -p windows -a x64 -m releasedbg -y
env -u DD_DEPLOY xmake build -P . level_up_buff

# 离线单测（默认不构建，需显式指定）
env -u DD_DEPLOY xmake build -P . level_up_buff_test
build/windows/x64/releasedbg/level_up_buff_test.exe   # 期望 ALL PASS
```

产物：`build/windows/x64/releasedbg/level_up_buff.dll`。

部署到测试目录（游戏必须先关闭；`DD_DEPLOY=1` 才允许写游戏目录）：

```bash
export DDPath="D:/Program Files (x86)/Steam/steamapps/common/DarkestDungeon_Dev"
export DD_DEPLOY=1
xmake f -P . -p windows -a x64 -m releasedbg -y   # 重新配置以写入 dd.mod
xmake build -P . level_up_buff
python -B D:/workplace/DD.ModLoader/tools/rig.py status
python -B D:/workplace/DD.ModLoader/tools/rig.py verify-real
```

目标：`<游戏根目录>\mods\LevelUpBuff\level_up_buff.dll`。装好后在加载器配置工具里勾选
`Level Up Buff` 并重启游戏。日志：`<游戏根目录>\DDModLoader\log\level_up_buff.log`。

---

## 3. 逆向基准与实现

基准：`_windows/win64/Darkest.exe`，SHA1 `9db2d73b89aa034e2055df65a139403e18df641f`，
ImageBase `0x140000000`。以下为 RVA；离线版不同，靠特征码定位并校验。

| RVA | 作用 |
| --- | --- |
| `5D4950` | `RefreshSkills`，升级时由 `OnRaidFinish` 调用（技能解锁 / 等级条刷新）。**hook 点**，偷 9 字节（`push r14` + `sub rsp,0xD0`），入口无 rip 相对、无跳入偷取区。 |
| `587793` | `OnRaidFinish` 里 `call RefreshSkills`。前面 `587784 cmp edi,esi / 587786 je` 保证只在整数等级变化时进入；detour 用返回地址 `+587798` 过滤，避免其它 3 个调用点误触发。 |
| `5D8B70` | `Actor::GetResolveLevel()`，Hero 虚表槽 `0x168`。直接从虚表槽取当前函数拿等级（只读），兼容 `HeroLevelCap` 的原地 detour。 |
| `482360` | 按库 id 加 buff 的辅助函数 `AddBuffById(Actor**, uint32 hash, int sourcedata, int source)`。查库 + 复制实例 + duration=-1 + 写 source/data + 槽 13 AddBuff + 析构临时实例。 |
| `482480` | `Buff::Instance` 复制构造（由 `482360` 内部调用）。 |
| `5CE3C0` | Hero 的槽 13 `AddBuff`。 |
| `E8A288` | `.?AVHero@@` 虚表；槽 `0x168` = `GetResolveLevel`。 |

结构偏移（相对 `RefreshSkills` 的 self，即 `Hero+8`，与 `HeroLevelCap` 一致）：

| 偏移 | 含义 |
| --- | --- |
| `+0x1306` | 非英雄标记，非 0 跳过 |
| `+0x1320` | `ActorClass*`，其 `+8` 是内嵌 `char[0x40]` 职业 id |
| `+0x460` | `Buff::Group`：first / last / end 三个指针，元素步长 `0x418` |
| `+0xAC` | `GroupEntry+0xAC` = `Instance+0xA4`，buff id 哈希 |

id 哈希与游戏一致：`h = h * 53 + byte`（uint32 截断）。

做法：

1. 插件启动扫描 `.info.darkest`，建立「职业 → buff 规则」表；**没有任何规则时不碰游戏**。
2. 用唯一特征码定位 `RefreshSkills` / 升级调用点 / `AddBuffById` / `GetResolveLevel` / buff 组布局。
3. **全有或全无**：入口偷取字节、call 目标、辅助函数内部字节、Hero 虚表槽 `0x168`、规则非空
   全部校验通过后才写任何字节；任一项不符就一个字节都不写。
4. 在 `RefreshSkills` 入口打 detour：先无条件调用原函数（保持原版技能解锁 / 等级条刷新），
   再经虚表取当前等级。**补加模式（默认开）**：只要英雄刷新技能就按当前等级检查规则，
   命中后调用 `482360` 挂 buff；因此读档时已满级、或中途装 MOD 的英雄也能拿到，
   不局限于升级那一瞬间。真正的升级点（`ret=+587798`）会额外记一条日志。
5. 按 buff id 哈希的「份数」补齐（扫描 `Actor+0x460` 组）：目标份数 = 本等级命中该 id 的规则条数
   （同一 id 写两遍 = 2 份），实有份数不足才补，重复刷新不会越叠越多。
   `.stack true` 只在真正的升级点叠加（每次刷新都加会把 UI 刷新也算进去）；
   `.stack false`（默认）则永久维持目标份数——被来源规则清掉后会在下次刷新补回。
   热路径日志节流，计数器无条件累加，区分「hook 没跑到」和「跑了但判断没命中」。

detour 只在调用点读游戏对象、调用游戏自己的加 buff 函数，**不跨 CRT 动游戏容器**；
buff 实例由游戏自己的复制构造 / 析构管理。

---

## 4. 验证层级与限制

- 本次完成：**离线单测**（info 解析、哈希、覆盖优先级、参数校验、重复 id）与 AOB 特征码在
  基准 exe 上的唯一性校验；失败路径（校验不符）确认一个字节都不写。
- 曾在真实游戏里运行过早期版本，日志显示「LevelUpRefreshCall / GetResolveLevel pattern not
  found」→ 补丁根本没安装；根因是 `E8` 后 rel32 被当成精确字节比较、以及 `HeroLevelCap`
  先 hook 了 `GetResolveLevel`。这两处已修，**修复版尚未重新实机验收**。
- 仅适配上述 SHA1 的 Steam 版 exe；游戏更新后校验会主动拒绝安装。
- detour 装在 `RefreshSkills` 入口，与同样 hook `5D4950` 的插件冲突；当前
  `knowledge/dd1/hooks.md` 清单中没有。与 `HeroLevelCap` 共存已处理：等级不再按入口特征码
  定位，而是直接取 Hero 虚表槽 `0x168` 当前指向的函数（原地 detour 也兼容）。
- **生效时机**：默认按「补加模式」运行——英雄每次刷新技能（`RefreshSkills`，含进城、
  读档、任务结束、部分 UI 操作）都会按当前等级补齐 buff。所以**已经满级的角色**无需再升一级，
  下一次刷新就会拿到；但 buff 栏要等刷新才会出现，不是实时。若来源回城会清（如 `bsrc_town`），
  清掉后会在下次刷新补回；想要永久驻留请用 `bsrc_town_event` / `bsrc_district`。
- `HeroLevelCap` 把等级变化判断 `je` 改成 NOP 后，升级块的 `RefreshSkills` 调用更频繁，
  但按份数补齐保证同一 buff 不会被重复叠加。
- 一个 buff 的生效规则（stat_type / rule_type / amount 等）完全由你在 buff JSON 里定义；
  本插件不解析、不改写这些字段。

---

## 5. 排错

先看 `<游戏根目录>\DDModLoader\log\level_up_buff.log`：

| 日志 | 含义 / 处理 |
| --- | --- |
| `no level_up_buff blocks found` | DLL 正常，但没扫到任何规则；检查文件是否在 `heroes/<职业>/<职业>.info.darkest` |
| `V1 stolen prologue mismatch` | `RefreshSkills` 入口字节不符：exe 版本不符或别的插件先 hook 了它 |
| `V2 level-up call target ... != RefreshSkills` | 升级调用点特征码命中但不是预期 call，版本不符 |
| `V3 AddBuffById core bytes not inside helper` | 辅助函数布局不符，版本不符 |
| `V4 Hero vtable slot 0x168 is not a usable GetResolveLevel` | 虚表槽没指向 `.text` 里的合法函数（版本不符或被改表） |
| `installed: ... rules=N classes=M` | 补丁装上了；N/M 是扫到的规则数 / 职业数 |
| `RefreshSkills caller: +XXXXXX (LEVEL UP)` | 诊断：记下实际调用来源；带 `(LEVEL UP)` 的是升级点 |
| `level-up hook: ret=+587798` | 真正的升级点命中；补加模式下即使没这行，buff 也可能已在别的刷新点加上 |
| `buff added: id=... hash=...` | 实际补上了 buff；`g_skipped` 涨说明份数已够被跳过 |
| 满级角色没看到 buff | 先确认 `.level` 写的是当前等级（**精确匹配**：角色 7 级只写 `.level 6` 不会补加，要写 `.level 7` 或 `.level 6 .level 7`）；再确认日志有 `buff added`。`bsrc_district`/`bsrc_town_event`/`bsrc_vampire` 不在 buff 栏显示图标，请直接看抗性数值 |
| `AddBuffById threw SEH` | 游戏加 buff 函数抛异常；检查 buff 定义是否合法 |

回退：

- 功能级：删掉 info 里的 `level_up_buff:` 行并重启游戏，恢复原版行为，不需要删 DLL。
- 插件级：在 `<游戏根目录>\DDModLoader\cfg\DDModLoader.cfg` 里写 `0|<绝对路径>`。
- 完全卸载：删除 `<游戏根目录>\mods\LevelUpBuff\`。
