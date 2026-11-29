#include "Hooks.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace LevelUpBuff::Hooks {
namespace {

using namespace DKUtil::Alias;

// 基准：_windows/win64/Darkest.exe SHA1 9db2d73b89aa034e2055df65a139403e18df641f
// RefreshSkills(5D4950) 入口，偷 9 字节 = push r14 + sub rsp,0xD0（两条完整指令）。
// 无 rip 相对、无跳入偷取区（已用 x 查询 5D4952/5D4955/5D4959 均 0 引用）。
constexpr std::array<std::uint8_t, 16> kRefreshPattern{
    0x41, 0x56, 0x48, 0x81, 0xEC, 0xD0, 0x00, 0x00,
    0x00, 0x48, 0x8B, 0x05, 0x60, 0x25, 0xAC, 0x00,
};
constexpr std::array<std::uint8_t, 9> kStolenBytes{
    0x41, 0x56, 0x48, 0x81, 0xEC, 0xD0, 0x00, 0x00, 0x00,
};

// Roster::System::OnRaidFinish 里的升级刷新调用点：
//   49 8B 0E        mov rcx,[r14]        ; rcx = Hero
//   48 83 C1 08     add rcx,8            ; RefreshSkills 的 self = Hero+8
//   E8 rel32        call RefreshSkills
//   33 D2           xor edx,edx
//   41 B8 B0 00 00 00
//   48 8D 8D ...
// 只在「整数等级发生变化」时进入这一块（587784 cmp edi,esi / 587786 je 58792C）。
// 用它给 hook 一个额外的同一性判据，并确认 call 目标就是 RefreshSkills。
constexpr std::array<std::uint8_t, 22> kLevelUpCallPattern{
    0x49, 0x8B, 0x0E, 0x48, 0x83, 0xC1, 0x08, 0xE8,
    0x00, 0x00, 0x00, 0x00, 0x33, 0xD2, 0x41, 0xB8,
    0xB0, 0x00, 0x00, 0x00, 0x48, 0x8D,
};
// E8 后 4 字节是 call rel32，每次编译都可能不同，必须忽略。
constexpr std::array<std::uint8_t, 22> kLevelUpCallMask{
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};
constexpr std::size_t kCallRelOffset = 7;   // E8 在特征码里的下标
constexpr std::size_t kCallReturnOffset = 12;  // 返回地址 = 调用点 + 5

// 按库 id 加 buff 的游戏辅助函数（482360）：
//   void __fastcall AddBuffById(Actor** actorSlot, uint32 idHash, int sourcedata, int source)
// 它自己查 Buff::Library、用 482480 复制实例、把 duration 设为 -1（永久）、
// 写 source/sourcedata，再经英雄虚表槽 13（AddBuff）挂上，最后销毁临时实例。
// 全程用游戏自己的 CRT / 分配器，不跨 CRT 动游戏容器。
constexpr std::array<std::uint8_t, 14> kAddByIdPattern{
    0x40, 0x53, 0x56, 0x57, 0x48, 0x81, 0xEC,
    0x40, 0x04, 0x00, 0x00, 0x48, 0x8B, 0x05,
};
constexpr std::array<std::uint8_t, 28> kAddByIdCorePattern{
    0xC7, 0x44, 0x24, 0x6C, 0xFF, 0xFF, 0xFF, 0xFF,  // duration = -1
    0x48, 0x8B, 0x0B, 0x48, 0x8B, 0x01,              // vtable
    0x41, 0xB1, 0x01,                                // mov r9b,1 (refresh)
    0x45, 0x33, 0xC0,                                // xor r8d,r8d (source=null)
    0x48, 0x8D, 0x54, 0x24, 0x20,                    // lea rdx,[inst]
    0xFF, 0x50, 0x68,                                // call [rax+0x68] (slot 13)
};

// GetResolveLevel(5D8B70) 的原版入口前几字节；只用于确认虚表槽指向的是合法函数。
// 不靠完整入口特征码定位，因为 HeroLevelCap 会先对 5D8B70 做原地 detour。
constexpr std::array<std::uint8_t, 17> kGetLevelPattern{
    0x40, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x80, 0xB9,
    0x06, 0x13, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xF9, 0x74,
};
constexpr std::uintptr_t kRvaHeroVtable = 0xE8A288;
constexpr std::uintptr_t kSlotGetLevel = 0x168;

// buff 组布局校验：组步长 0x418（5C4F95），组内 Instance 的 id 哈希在 +0xA4
// （GroupEntry+0xAC，5F3823 的 mov eax,[rdx+0xAC]）。两条都是 .text 唯一命中。
constexpr std::array<std::uint8_t, 8> kStridePattern{ 0x48, 0x81, 0x43, 0x08, 0x18, 0x04, 0x00, 0x00 };
constexpr std::array<std::uint8_t, 6> kHashOffsetPattern{ 0x8B, 0x82, 0xAC, 0x00, 0x00, 0x00 };

// 结构偏移（相对 RefreshSkills 的 self，即 Hero+8，与 HeroLevelCap 一致）
constexpr std::ptrdiff_t kOffActorNoLevel = 0x1306;
constexpr std::ptrdiff_t kOffActorClass = 0x1320;
constexpr std::ptrdiff_t kOffClassId = 0x8;
constexpr std::ptrdiff_t kOffBuffGroup = 0x460;   // Actor+0x460 -> Buff::Group
constexpr std::ptrdiff_t kGroupStride = 0x418;
constexpr std::ptrdiff_t kOffGroupHash = 0xAC;    // GroupEntry+0xAC = Instance+0xA4
constexpr std::size_t kMaxBuffEntries = 4096;

using RefreshFn = void(__cdecl*)(void* self);
using AddByIdFn = void(__fastcall*)(void** actorSlot, std::uint32_t idHash, int sourcedata, int source);
using GetLevelFn = float(__cdecl*)(void* self);

RefreshFn g_original = nullptr;
AddByIdFn g_addById = nullptr;
GetLevelFn g_getLevel = nullptr;
BuffRuleMap g_rules;
std::uintptr_t g_moduleBase = 0;
std::uintptr_t g_levelUpReturn = 0;   // 升级调用点的返回地址（VA）

std::atomic<std::uint64_t> g_hits{ 0 };        // 所有 RefreshSkills 调用，无条件计数
std::atomic<std::uint64_t> g_upgradeHits{ 0 }; // 来自升级调用点的调用
std::atomic<std::uint64_t> g_added{ 0 };       // 实际加上的 buff 条数
std::atomic<std::uint64_t> g_skipped{ 0 };     // 因已存在而跳过的条数

// 补加模式：英雄每次 RefreshSkills 都按当前等级补齐 buff（读档/满级/中途装 MOD 也能生效）。
// 默认开启；如需回到「仅升级瞬间触发」的旧行为，可在编译期改成 false。
constexpr bool g_backfill = true;

// 诊断：记录 RefreshSkills 的实际调用来源（返回地址 RVA）。只在热路径外记，且不写游戏内存。
constexpr std::size_t kMaxCallers = 32;
std::uintptr_t g_callers[kMaxCallers]{};
std::atomic<int> g_callerCount{ 0 };

void RecordRefreshCaller(std::uintptr_t ret)
{
    const std::uintptr_t rva = ret - g_moduleBase;
    if (!g_moduleBase || rva < 0x1000 || rva > 0xc71000) return;
    const int n = g_callerCount.load(std::memory_order_relaxed);
    if (n >= kMaxCallers) return;
    for (int i = 0; i < n; ++i) {
        if (g_callers[i] == rva) return;
    }
    g_callers[n] = rva;
    g_callerCount.fetch_add(1, std::memory_order_relaxed);
    INFO("RefreshSkills caller: +{:X} {}", rva, rva == g_levelUpReturn ? "(LEVEL UP)" : "");
}

std::uint8_t* FindUnique(const std::uint8_t* text, std::size_t size,
    const std::uint8_t* pattern, const std::uint8_t* mask, std::size_t length, const char* tag)
{
    if (!text || length == 0 || length > size) return nullptr;
    const std::uint8_t* end = text + size - length;
    std::size_t count = 0;
    std::uint8_t* first = nullptr;
    for (const std::uint8_t* p = text; p <= end; ++p) {
        bool same = true;
        if (mask) {
            for (std::size_t i = 0; i < length && same; ++i) {
                if ((p[i] & mask[i]) != (pattern[i] & mask[i])) same = false;
            }
        } else {
            same = std::memcmp(p, pattern, length) == 0;
        }
        if (!same) continue;
        ++count;
        if (count == 1) first = const_cast<std::uint8_t*>(p);
        if (count > 1) break;
    }
    if (count == 0) {
        WARN("{}: pattern not found; NOT patching", tag);
        return nullptr;
    }
    if (count > 1) {
        WARN("{}: ambiguous ({} hits); NOT patching", tag, count);
        return nullptr;
    }
    return first;
}

bool TryReadVtableSlot(std::uintptr_t base, std::uintptr_t& slot)
{
    slot = 0;
    __try {
        const auto* vt = reinterpret_cast<const std::uint8_t*>(base + kRvaHeroVtable);
        slot = *reinterpret_cast<const std::uintptr_t*>(vt + kSlotGetLevel);
        return slot != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        slot = 0;
        return false;
    }
}

// SEH 辅助：只检查函数入口字节，原版入口或别的插件装的跳转都算合法。
bool LooksLikeGetLevel(std::uintptr_t addr)
{
    __try {
        const auto* p = reinterpret_cast<const std::uint8_t*>(addr);
        return std::memcmp(p, kGetLevelPattern.data(), 5) == 0 ||
            p[0] == 0xE9 || p[0] == 0xEB;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// SEH 辅助：函数里只允许 POD，不能出现需要展开的 C++ 对象（C2712）。
bool TryReadActor(const void* self, bool& special, char id[64])
{
    special = false;
    id[0] = 0;
    __try {
        const auto* actor = static_cast<const std::uint8_t*>(self);
        special = actor[kOffActorNoLevel] != 0;
        if (special) return true;
        const void* const* cls = reinterpret_cast<const void* const*>(actor + kOffActorClass);
        return *cls != nullptr && ReadInlineId(static_cast<const char*>(*cls) + kOffClassId, id);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 扫描 Buff::Group，统计 id 哈希当前挂在英雄身上的份数。
// 用份数而非布尔，是为了支持「同一 id 写两遍 = 加两份」且重复刷新不会越叠越多。
std::size_t CountBuffId(const void* self, std::uint32_t hash)
{
    __try {
        const auto* actor = static_cast<const std::uint8_t*>(self);
        const auto* group = actor + kOffBuffGroup;
        const auto* first = *reinterpret_cast<const std::uint8_t* const*>(group);
        const auto* last = *reinterpret_cast<const std::uint8_t* const*>(group + sizeof(void*));
        if (!first || !last || last < first) return 0;
        const std::size_t count = static_cast<std::size_t>(last - first) / kGroupStride;
        if (count == 0 || count > kMaxBuffEntries) return 0;
        std::size_t found = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto* entry = first + i * kGroupStride;
            if (*reinterpret_cast<const std::uint32_t*>(entry + kOffGroupHash) == hash) ++found;
        }
        return found;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool MatchesLevel(const BuffRule& rule, int level)
{
    if (rule.levels.empty()) return true;
    for (const int want : rule.levels) {
        if (want == level) return true;
    }
    return false;
}

// 按「应有份数 - 实有份数」补齐，天然幂等：重复刷新不会越叠越多。
// fromUpgrade=false（补加扫描）时跳过 .stack true 的规则，避免每次 UI 刷新都叠一条。
void ApplyOne(void* self, const BuffRule& rule, std::size_t want, bool fromUpgrade)
{
    if (rule.stack && !fromUpgrade) return;
    const std::uint32_t hash = rule.hash;

    if (rule.stack) {
        // .stack true：升级点每次都加 want 份（每条规则一份）。
        want = 1;
    }

    const std::size_t have = CountBuffId(self, hash);
    if (have >= want) {
        ++g_skipped;
        return;
    }

    void* actor = self;  // AddBuffById 的第一个参数是 Actor**
    for (std::size_t n = have; n < want; ++n) {
        __try {
            g_addById(&actor, hash, rule.sourcedata, rule.source);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            WARN("AddBuffById threw SEH for id={} hash={:08X}", rule.id, hash);
            return;
        }
        ++g_added;
        if (g_added.load(std::memory_order_relaxed) <= 32) {
            INFO("buff added: class-buff id={} hash={:08X} source={} data={} stack={}",
                rule.id, hash, LevelUpBuff::BuffSourceName(rule.source), rule.sourcedata, rule.stack);
        }
    }
}

void ApplyLevelUpBuffs(void* self, int level, bool fromUpgrade)
{
    bool special = false;
    char id[64] = {};
    if (!TryReadActor(self, special, id) || special || id[0] == 0) return;

    const auto it = g_rules.find(LevelUpBuff::Lower(id));
    if (it == g_rules.end()) return;

    const auto& list = it->second;
    // 按 hash 聚合本等级应加的份数：同一 id 写两遍 => want=2。
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& rule = list[i];
        if (!MatchesLevel(rule, level)) continue;

        std::size_t want = 0;
        for (const auto& other : list) {
            if (other.hash == rule.hash && MatchesLevel(other, level)) ++want;
        }

        // 同一 hash 只处理一次（后续同 hash 规则会在第一次里一次性补齐）。
        bool alreadyHandled = false;
        for (std::size_t j = 0; j < i; ++j) {
            if (list[j].hash == rule.hash && MatchesLevel(list[j], level)) {
                alreadyHandled = true;
                break;
            }
        }
        if (alreadyHandled) continue;

        ApplyOne(self, rule, want, fromUpgrade);
    }
}

// 升级时的等级：经 Hero 虚表槽 0x168 调回游戏自己的 GetResolveLevel（只读）。
// 调用发生在 OnRaidFinish 加完 XP 之后，返回值与游戏判定升级用的同一个。
int CurrentLevel(void* self)
{
    if (!g_getLevel || !self) return -1;
    float level = 0.0f;
    __try {
        level = g_getLevel(self);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    if (level < 0.0f || level > 1000.0f) return -1;
    return static_cast<int>(level);  // 与游戏的 cvttss2si 一致：截断
}

void __cdecl RefreshSkillsDetour(void* self)
{
    const std::uint64_t hit = ++g_hits;
    const std::uintptr_t ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const bool fromUpgrade = ret == g_levelUpReturn;

    // 诊断：记录前若干次调用的返回地址 RVA（每次唯一地址只记一次）。
    if (hit <= 512) RecordRefreshCaller(ret);

    // 先把原函数完整跑完，保持原版技能解锁 / 等级条刷新行为。
    if (g_original) g_original(self);

    // 补加模式（默认开）：英雄每次刷新技能时，都按当前等级补挂尚未存在的 buff。
    // 这样「读档时已满级」「中途装 MOD」的英雄也能拿到，而不只限于升级那一瞬间。
    // HasBuffId 去重保证不会重复叠加；`.stack true` 的规则每次刷新仍会再加一条，
    // 所以这类规则只交给真正的升级点触发，避免每次 UI 刷新都叠。
    if (!g_backfill && !fromUpgrade) return;
    if (fromUpgrade) ++g_upgradeHits;
    if (g_upgradeHits.load(std::memory_order_relaxed) <= 16 && fromUpgrade) {
        INFO("level-up hook: ret=+{:X}", ret - g_moduleBase);
    }

    const int level = CurrentLevel(self);
    if (level < 0) {
        if (hit <= 16) WARN("hook hit but level unreadable; skipping");
        return;
    }
    ApplyLevelUpBuffs(self, level, fromUpgrade);
}

}  // namespace

bool Install(const BuffRuleMap& rules)
{
    if (rules.empty()) {
        INFO("no level_up_buff rules found; game left untouched");
        return false;
    }

    const auto base = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
    if (!base) {
        WARN("cannot get module base; NOT patching");
        return false;
    }

    dku::Hook::Module module{ base };
    const auto [text, textSize] = module.section(dku::Hook::Module::Section::textx);
    const auto* textPtr = reinterpret_cast<const std::uint8_t*>(text);

    auto* const refreshSite = FindUnique(textPtr, textSize,
        kRefreshPattern.data(), nullptr, kRefreshPattern.size(), "RefreshSkills");
    auto* const callSite = FindUnique(textPtr, textSize,
        kLevelUpCallPattern.data(), kLevelUpCallMask.data(), kLevelUpCallPattern.size(), "LevelUpRefreshCall");
    auto* const addByIdSite = FindUnique(textPtr, textSize,
        kAddByIdPattern.data(), nullptr, kAddByIdPattern.size(), "AddBuffById");
    auto* const coreSite = FindUnique(textPtr, textSize,
        kAddByIdCorePattern.data(), nullptr, kAddByIdCorePattern.size(), "AddBuffByIdCore");
    auto* const strideSite = FindUnique(textPtr, textSize,
        kStridePattern.data(), nullptr, kStridePattern.size(), "BuffGroupStride");
    auto* const hashSite = FindUnique(textPtr, textSize,
        kHashOffsetPattern.data(), nullptr, kHashOffsetPattern.size(), "BuffHashOffset");
    if (!refreshSite || !callSite || !addByIdSite || !coreSite || !strideSite || !hashSite) {
        WARN("Incompatible game version, NOT patching");
        return false;
    }

    // GetResolveLevel 不再靠入口特征码定位：HeroLevelCap 等插件可能已经 hook 了它。
    // 虚表槽 0x168 就是游戏当前实际调用的函数地址，直接取用即可（原地 detour 也兼容）。
    std::uintptr_t slot = 0;
    bool vtableOk = false;
    bool levelPrologueOk = false;
    if (TryReadVtableSlot(base, slot) && slot >= reinterpret_cast<std::uintptr_t>(textPtr) &&
        slot < reinterpret_cast<std::uintptr_t>(textPtr) + textSize) {
        levelPrologueOk = LooksLikeGetLevel(slot);
        vtableOk = levelPrologueOk;
    }
    if (!vtableOk) {
        WARN("V4 Hero vtable slot 0x168 is not a usable GetResolveLevel (+{:X})",
            slot ? slot - base : 0);
        return false;
    }

    // 全有或全无：所有校验先过，再写任何字节。
    const auto refreshAddr = reinterpret_cast<std::uintptr_t>(refreshSite);
    const auto callAddr = reinterpret_cast<std::uintptr_t>(callSite);
    const auto addByIdAddr = reinterpret_cast<std::uintptr_t>(addByIdSite);
    const auto levelAddr = slot;
    const auto refreshRva = refreshAddr - base;
    const auto addByIdRva = addByIdAddr - base;
    const auto levelRva = levelAddr - base;

    bool verified = std::memcmp(refreshSite, kStolenBytes.data(), kStolenBytes.size()) == 0;
    if (!verified) WARN("V1 stolen prologue mismatch at +{:X}", refreshRva);

    // kCallRelOffset 是 E8 的下标；rel32 从 E8 后面一字节开始。
    const auto rel = *reinterpret_cast<const std::int32_t*>(callSite + kCallRelOffset + 1);
    const auto callTarget = callAddr + kCallRelOffset + 5 + static_cast<std::uintptr_t>(static_cast<std::int64_t>(rel));
    const bool callOk = callTarget == refreshAddr;
    if (!callOk) WARN("V2 level-up call target +{:X} != RefreshSkills +{:X}",
        callTarget - base, refreshRva);
    verified = verified && callOk;

    const bool coreInside = coreSite > addByIdSite &&
        static_cast<std::size_t>(coreSite - addByIdSite) < 0x100;
    if (!coreInside) WARN("V3 AddBuffById core bytes not inside helper");
    verified = verified && coreInside;

    std::size_t ruleCount = 0;
    for (const auto& [cls, list] : rules) {
        ruleCount += list.size();
    }
    if (ruleCount == 0) {
        WARN("V5 no valid rules; NOT patching");
        return false;
    }

    if (!verified) {
        WARN("verification failed; NOT patching");
        return false;
    }

    g_rules = rules;
    g_moduleBase = base;
    g_levelUpReturn = callAddr + kCallReturnOffset;
    g_addById = reinterpret_cast<AddByIdFn>(addByIdAddr);
    g_getLevel = reinterpret_cast<GetLevelFn>(levelAddr);

    g_original = dku::Hook::write_detour<kStolenBytes.size()>(refreshAddr, &RefreshSkillsDetour);
    if (!g_original) {
        WARN("write_detour failed; NOT patching");
        return false;
    }

    const bool writeback = refreshSite[0] == 0xE9 || refreshSite[0] == 0xEB;
    if (!writeback) WARN("V6 detour writeback mismatch at +{:X}", refreshRva);

    INFO("installed: RefreshSkills +{:X} (stolen={}), upgrade call +{:X}, AddBuffById +{:X}, GetResolveLevel +{:X}, rules={}, classes={}",
        refreshRva, kStolenBytes.size(), callAddr - base, addByIdRva, levelRva, ruleCount, rules.size());
    INFO("counters: hits / upgradeHits / added / skipped are written to this log on demand");
    return true;
}

}  // namespace LevelUpBuff::Hooks
