#include "Hooks.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace HeroLevelCap::Hooks {
namespace {

using namespace DKUtil::Alias;

// 基准：_windows/win64/Darkest.exe SHA1 9db2d73b89aa034e2055df65a139403e18df641f
// 入口偷 6 字节：40 57          push r15
//                48 83 EC 30    sub rsp,30h
constexpr std::array<std::uint8_t, 17> kGetLevelPattern{
    0x40, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x80, 0xB9, 0x06,
    0x13, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xF9, 0x74,
};
constexpr std::array<std::uint8_t, 6> kStolenBytes{ 0x40, 0x57, 0x48, 0x83, 0xEC, 0x30 };

// Roster::System::OnRaidFinish 里的 XP 封顶（只用于同一性校验，绝不修改）：
//   3B C2           cmp eax,edx        (edx = 阈值表最后一项)
//   0F 42 D0        cmovb edx,eax
//   89 91 30 13 00 00                  mov [rcx+1330h],edx
// 保留游戏原生的 cmovb：XP 封顶完全交给游戏自己的阈值表（数据覆盖把它补到 8 项、
// 末项 60）。绝不能把它改成直通——那样 XP 会无限增长，只能靠 detour 回写 Hero+0x1328
// 来封顶，而 GetResolveLevel 会被通用 thunk 用任意 Actor 子类的 this 调用，
// 往非 Hero 对象写就是堆破坏、读档闪退。详见 README §4.2/§4.3。
constexpr std::array<std::uint8_t, 21> kClampPattern{
    0x49, 0x8B, 0x0E, 0x8B, 0x81, 0x30, 0x13, 0x00, 0x00, 0x3B, 0xC2,
    0x0F, 0x42, 0xD0, 0x89, 0x91, 0x30, 0x13, 0x00, 0x00, 0x49,
};
constexpr std::size_t kClampOffset = 9;  // 3B C2 在特征码里的位置
constexpr std::array<std::uint8_t, 5> kExpectedClamp{ 0x3B, 0xC2, 0x0F, 0x42, 0xD0 };

// UI::CampaignAssets::Load（7BB9B0）里等级图标加载循环：
//   FF C3           inc ebx
//   83 FB 07        cmp ebx,7        <- 只加载 lvl0..lvl6
//   0F 82 ...       jb  循环开头
// 把边界改成实际存在的最高图标 +1，才会去加载 lvl7 及以上的 PNG。
// 只加载真实存在的图（仓库预装到 lvl10）；不请求 lvl11..20 那些不存在的资源，
// 避免向资源管理器塞无效请求（与玩家调大 max_resource_entries 后的崩溃相关）。
constexpr std::array<std::uint8_t, 7> kIconLoopPattern{ 0xFF, 0xC3, 0x83, 0xFB, 0x07, 0x0F, 0x82 };
constexpr std::size_t kIconBoundOffset = 4;  // cmp 的 imm8
constexpr std::uint8_t kIconBoundValue = 11;  // lvl0..lvl10（当前预装范围）

// 名册卡片底图加载循环（62DB90 内，紧跟在 res%d 拼名之后）：
//   FF C3           inc ebx
//   83 FB 07        cmp ebx,7        <- 只加载 rosterelement_res1..6
//   7C B0           jl  循环开头
// 这个容器是按 level-1 下标取用的（6AFCE4: lea edx,[rbx-1]; shl rdx,4; add rdx,[容器]），
// 只有 6 项时 7 级会读到容器末尾之外，所以必须一起放宽。
constexpr std::array<std::uint8_t, 9> kRosterLoopPattern{
    0xFF, 0xC3, 0x83, 0xFB, 0x07, 0x7C, 0xB0, 0x48, 0x8D,
};
constexpr std::size_t kRosterBoundOffset = 4;  // cmp 的 imm8
constexpr std::uint8_t kRosterBoundValue = 21;  // res1..res20（当前预装范围）

// OnRaidFinish 里的等级变化判断：
//   3B FE           cmp edi,esi     (edi=加xp前等级, esi=加xp后等级)
//   0F 84 A0 01 00 00              je 58792C  (相等就跳过技能刷新/等级条更新)
// 原版靠"整数等级变化"触发升级刷新。本插件把等级按职业上限截断后，XP 封顶到表末项时
// 加经验前后可能返回同一个值（职业上限低于表能表达的最高等级时尤其明显），游戏会
// 误判"等级没变"而跳过技能解锁与等级条刷新。把这些 je 改成 NOP，让刷新每次都执行；
// RefreshSkills(5D4950) 和 HeroLogItem 写入都是幂等的，重复执行无副作用。
// 这是安装阶段的游戏代码补丁，不写任何游戏对象内存。
constexpr std::array<std::uint8_t, 10> kLevelChangePattern{
    0x3B, 0xFE, 0x0F, 0x84, 0xA0, 0x01, 0x00, 0x00, 0x49, 0x8B,
};
constexpr std::size_t kLevelChangeJumpOffset = 2;  // 0F 84 在特征码里的位置
constexpr std::array<std::uint8_t, 6> kLevelChangePatch{ 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };

// 加权随机选择（4D6340，遭遇/掉落表 "entries"/"chances"）里的等级上界过滤：
//   8B 47 48           mov eax,[rdi+0x48]      ; 请求等级
//   3B 44 11 4C        cmp eax,[entry+0x4c]    ; min_level
//   72 0B              jb  no_match
//   3B 44 11 50        cmp eax,[entry+0x50]    ; max_level（原版 6）
//   77 05              ja  no_match            <- 等级>max 就跳过这条 entry
// 等级被提到 7 后，所有 entry 的 max_level=6 全被跳过，entries/chances 都空，
// 函数末尾 entries[size-1] 变成 entries[-1] 越界读 -> 0xC0000005，进地牢必崩。
// 把这个 ja 改成 NOP：只保留 min_level 下界过滤，等级超过 max 的 entry 也参与，
// 高等级英雄按满级 entry 处理（原版满级 6 的行为）。6 级及以下不受影响。
constexpr std::array<std::uint8_t, 17> kLootLevelPattern{
    0x8B, 0x47, 0x48, 0x3B, 0x44, 0x11, 0x4C, 0x72, 0x0B,
    0x3B, 0x44, 0x11, 0x50, 0x77, 0x05, 0x41, 0xB0,
};
constexpr std::size_t kLootJaOffset = 13;  // 77 05 在特征码里的位置
constexpr std::array<std::uint8_t, 2> kLootJaPatch{ 0x90, 0x90 };
constexpr std::array<std::uint8_t, 2> kLootJaExpected{ 0x77, 0x05 };

// 上面那个过滤所在函数的入口（4D6340）。仅把 max_level 的 ja 改成 NOP 后，
// 仍有 7 级进本崩溃（事件查看器仍是 4D6501 entries[-1]），说明还有别的条件让
// 候选数组为空。入口 detour 做两件事：
//   1) 把 query+0x48（等级）临时压到原版上限 6，调用原函数后恢复；
//   2) 前 12 次调用记录 category/hash/等级/候选数/命中数，定位为何候选为空。
// query 是调用者栈上的查询结构，+0x48 是 int 等级；临时写+恢复不碰游戏持久状态。
constexpr std::uintptr_t kRvaLootSelect = 0x4D6340;
constexpr std::array<std::uint8_t, 6> kLootSelectStolen{ 0x48, 0x8B, 0xC4, 0x55, 0x53, 0x56 };
constexpr std::uint32_t kVanillaMaxLevel = 6;

// 函数尾部取候选数组最后一项的地方。候选为空时 dec ecx -> -1，
// mov ecx,[r9+rcx*4] 越界读，就是事件查看器里的 4D6501。兜底改为：候选为空时
// 退化为第 0 项（entries.begin），至少不再越界；正常路径字节语义不变。
constexpr std::uintptr_t kRvaLootEmptyGuard = 0x4D64F4;
constexpr std::array<std::uint8_t, 17> kLootEmptyGuardOriginal{
    0x48, 0x8B, 0x4D, 0xDF, 0x49, 0x2B, 0xC9, 0x48, 0xC1,
    0xF9, 0x02, 0xFF, 0xC9, 0x41, 0x8B, 0x0C, 0x89,
};

using LootSelectFn = void* (__cdecl*)(void* table, void* query);
LootSelectFn g_lootSelectOriginal = nullptr;
std::atomic<int> g_lootProbeCount{ 0 };
std::uint8_t* g_lootEmptyGuardCave = nullptr;

// 运行时地址（RVA）
constexpr std::uintptr_t kRvaRosterVariables = 0x118E0B8;  // 指针 -> vector<uint32>（阈值表）
constexpr std::uintptr_t kRvaHeroVtable = 0xE8A288;        // .?AVHero@@
constexpr std::uintptr_t kHeroVtableSlotGetLevel = 0x168;  // Actor::GetResolveLevel

// 结构偏移
constexpr std::ptrdiff_t kOffActorXp = 0x1328;
constexpr std::ptrdiff_t kOffActorNoLevel = 0x1306;
constexpr std::ptrdiff_t kOffActorClass = 0x1320;
constexpr std::ptrdiff_t kOffClassId = 0x8;  // ActorClass+8 是内嵌 char[0x40]
// XP 是 uint32，但游戏用 int32 做加法；超过这个量级直接按上限处理，避免溢出回绕。
constexpr std::uint32_t kXpSanityLimit = 1'000'000u;

using GetLevelFn = float(__cdecl*)(void* self);

GetLevelFn g_original = nullptr;
CapMap g_caps;
std::vector<std::uint32_t> g_thresholds;
std::atomic<std::uint64_t> g_hits{ 0 };
std::atomic<std::uint64_t> g_clamped{ 0 };
std::atomic<std::uint64_t> g_aboveVanilla{ 0 };

// DllMain 时游戏还没加载 roster.variables.json，阈值表要等第一次调用时再取。
std::once_flag g_thresholdOnce;
std::uintptr_t g_moduleBase = 0;
int g_maxCap = kDefaultCap;

std::uint8_t* FindUnique(const std::uint8_t* text, std::size_t size,
    const std::uint8_t* pattern, std::size_t length, const char* tag)
{
    if (!text || length == 0 || length > size) return nullptr;
    const std::uint8_t* end = text + size - length;
    std::size_t count = 0;
    std::uint8_t* first = nullptr;
    for (const std::uint8_t* p = text; p <= end; ++p) {
        if (std::memcmp(p, pattern, length) != 0) continue;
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

// SEH 辅助：这些函数里只允许 POD，不能出现需要展开的 C++ 对象（C2712）。
bool TryReadThresholdRange(std::uintptr_t base, const std::uint32_t*& begin, std::size_t& count)
{
    begin = nullptr;
    count = 0;
    __try {
        auto** holder = reinterpret_cast<std::uint8_t**>(base + kRvaRosterVariables);
        std::uint8_t* const vectorObject = *holder;
        if (!vectorObject) return false;
        const auto* first = *reinterpret_cast<const std::uint8_t**>(vectorObject);
        const auto* last = *reinterpret_cast<const std::uint8_t**>(vectorObject + 8);
        if (!first || !last || last < first) return false;
        const std::uintptr_t bytes = static_cast<std::uintptr_t>(last - first);
        begin = reinterpret_cast<const std::uint32_t*>(first);
        count = static_cast<std::size_t>(bytes / 4);
        return count > 0 && count <= 64;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        begin = nullptr;
        count = 0;
        return false;
    }
}

void EnsureLiveThresholds()
{
    std::call_once(g_thresholdOnce, [] {
        const std::uint32_t* begin = nullptr;
        std::size_t count = 0;
        if (g_moduleBase && TryReadThresholdRange(g_moduleBase, begin, count)) {
            g_thresholds = BuildThresholds(begin, count, g_maxCap);
            INFO("live thresholds loaded: {} entries, last={}", count, g_thresholds.back());
        }
    });
}

bool TryReadVtableSlot(std::uintptr_t base, std::uintptr_t& slot)
{
    slot = 0;
    __try {
        const auto* vt = reinterpret_cast<const std::uint8_t*>(base + kRvaHeroVtable);
        slot = *reinterpret_cast<const std::uintptr_t*>(vt + kHeroVtableSlotGetLevel);
        return slot != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        slot = 0;
        return false;
    }
}

bool TryReadActor(const void* self, bool& special, char id[64], bool& haveId, std::uint32_t& xp)
{
    special = false;
    haveId = false;
    xp = 0;
    __try {
        const auto* actor = static_cast<const std::uint8_t*>(self);
        special = actor[kOffActorNoLevel] != 0;
        if (special) return true;
        const void* const* cls = reinterpret_cast<const void* const*>(actor + kOffActorClass);
        haveId = *cls != nullptr && ReadInlineId(static_cast<const char*>(*cls) + kOffClassId, id);
        xp = *reinterpret_cast<const std::uint32_t*>(actor + kOffActorXp);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// 加权随机选择函数的只读探针。结构体只用 POD，才能在 __try 里安全使用。
struct LootProbe {
    std::uint32_t category;
    std::uint32_t hash;
    std::uint32_t level;
    std::uint32_t entries;
    std::uint32_t matches;
    std::uint32_t firstMin;
    std::uint32_t firstMax;
    bool ok;
};

LootProbe InspectLootQuery(void* table, void* query, std::uint32_t effectiveLevel)
{
    LootProbe p{};
    __try {
        const auto* q = static_cast<const std::uint8_t*>(query);
        p.category = *reinterpret_cast<const std::uint32_t*>(q);
        p.hash = *reinterpret_cast<const std::uint32_t*>(q + 0x44);
        p.level = *reinterpret_cast<const std::uint32_t*>(q + 0x48);

        // table[category] 是 24 字节一组：+0 键，+8 entries.begin，+0x10 entries.end。
        auto** groups = reinterpret_cast<std::uint8_t**>(table);
        auto** group = groups + static_cast<std::size_t>(p.category) * 3;
        const auto* begin = reinterpret_cast<const std::uint8_t*>(group[1]);
        const auto* end = reinterpret_cast<const std::uint8_t*>(group[2]);
        if (begin && end && end >= begin) {
            const std::uintptr_t bytes = static_cast<std::uintptr_t>(end - begin);
            p.entries = static_cast<std::uint32_t>(bytes / 0x130);
            for (std::uint32_t i = 0; i < p.entries; ++i) {
                const auto* e = begin + static_cast<std::size_t>(i) * 0x130;
                const std::uint32_t cat = *reinterpret_cast<const std::uint32_t*>(e);
                const std::uint32_t hash = *reinterpret_cast<const std::uint32_t*>(e + 0x44);
                const std::uint32_t min = *reinterpret_cast<const std::uint32_t*>(e + 0x4C);
                const std::uint32_t max = *reinterpret_cast<const std::uint32_t*>(e + 0x50);
                if (i == 0) {
                    p.firstMin = min;
                    p.firstMax = max;
                }
                // 与运行时一致：max_level 的 ja 已被 NOP，只保留下界与类别/hash 匹配。
                if (cat == p.category && (p.category != 3 || hash == p.hash) &&
                    effectiveLevel >= min) {
                    ++p.matches;
                }
            }
            p.ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p.ok = false;
    }
    return p;
}

void* LootSelectDetour(void* table, void* query)
{
    if (!g_lootSelectOriginal || !query) {
        return g_lootSelectOriginal ? g_lootSelectOriginal(table, query) : nullptr;
    }

    auto* q = static_cast<std::uint8_t*>(query);
    const std::uint32_t saved = *reinterpret_cast<const std::uint32_t*>(q + 0x48);
    const std::uint32_t effective = saved > kVanillaMaxLevel ? kVanillaMaxLevel : saved;
    const bool clamped = effective != saved;
    if (clamped) {
        *reinterpret_cast<std::uint32_t*>(q + 0x48) = effective;
    }

    const int n = g_lootProbeCount.fetch_add(1, std::memory_order_relaxed);
    if (n < 12) {
        const LootProbe p = InspectLootQuery(table, query, effective);
        if (p.ok) {
            INFO("loot select: cat={} hash={} level={}->{} entries={} matches={} e0.min={} e0.max={}",
                p.category, p.hash, p.level, effective, p.entries, p.matches, p.firstMin, p.firstMax);
        } else {
            WARN("loot select: cannot inspect query (cat/hash/level unavailable)");
        }
    }

    void* const result = g_lootSelectOriginal(table, query);
    if (clamped) {
        *reinterpret_cast<std::uint32_t*>(q + 0x48) = saved;
    }
    return result;
}

bool InstallLootEmptyGuard()
{
    auto* const site = reinterpret_cast<std::uint8_t*>(g_moduleBase + kRvaLootEmptyGuard);
    if (std::memcmp(site, kLootEmptyGuardOriginal.data(), kLootEmptyGuardOriginal.size()) != 0) {
        WARN("V13 loot empty-guard site bytes mismatch; NOT patching");
        return false;
    }

    constexpr std::size_t kCaveSize = 0x80;
    auto* cave = static_cast<std::uint8_t*>(::VirtualAlloc(
        nullptr, kCaveSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!cave) {
        WARN("VirtualAlloc for loot empty-guard cave failed");
        return false;
    }

    // 与原地字节等价，只是候选数 <=0 时用下标 0 而不是 -1。
    std::array<std::uint8_t, 45> code{
        0x48, 0x8B, 0x4D, 0xDF,             // mov rcx,[rbp-0x21]
        0x49, 0x2B, 0xC9,                   // sub rcx,r9
        0x48, 0xC1, 0xF9, 0x02,             // sar rcx,2
        0x48, 0x85, 0xC9,                   // test rcx,rcx
        0x7E, 0x04,                         // jle -> zero
        0xFF, 0xC9,                         // dec ecx
        0xEB, 0x04,                         // jmp -> load
        0x31, 0xC9,                         // zero: xor ecx,ecx
        0xEB, 0x04,                         // jmp -> compute
        0x41, 0x8B, 0x0C, 0x89,             // load: mov ecx,[r9+rcx*4]
        0x48, 0x69, 0xD9, 0x30, 0x01, 0x00, 0x00,  // imul rbx,rcx,0x130
        0x4A, 0x03, 0x5C, 0xF6, 0x08,       // add rbx,[rsi+r14*8+8]
        0xE9, 0, 0, 0, 0,                   // jmp back (patched below)
    };
    const std::uintptr_t back = reinterpret_cast<std::uintptr_t>(site) + kLootEmptyGuardOriginal.size();
    const std::int32_t backRel = static_cast<std::int32_t>(
        back - (reinterpret_cast<std::uintptr_t>(cave) + 40 + 5));
    std::memcpy(code.data() + 41, &backRel, sizeof(backRel));
    std::memcpy(cave, code.data(), code.size());

    const std::int32_t caveRel = static_cast<std::int32_t>(
        reinterpret_cast<std::uintptr_t>(cave) - (reinterpret_cast<std::uintptr_t>(site) + 5));
    std::array<std::uint8_t, kLootEmptyGuardOriginal.size()> patch{};
    patch[0] = 0xE9;  // jmp rel32
    std::memcpy(patch.data() + 1, &caveRel, sizeof(caveRel));
    for (std::size_t i = 5; i < patch.size(); ++i) patch[i] = 0x90;

    dku::Hook::WriteData(site, patch.data(), patch.size());
    ::FlushInstructionCache(::GetCurrentProcess(), site, patch.size());
    ::FlushInstructionCache(::GetCurrentProcess(), cave, code.size());
    g_lootEmptyGuardCave = cave;
    INFO("loot empty-guard: site +{:X} -> cave {}, back +{:X}",
        kRvaLootEmptyGuard, reinterpret_cast<void*>(cave), back - g_moduleBase);
    return true;
}

// 调用者探针：记录前若干个唯一返回地址（转成 RVA），用来确认游戏里到底是
// 谁在调用 GetResolveLevel（UI 显示 / 技能解锁 / 仅 OnRaidFinish）。
constexpr std::size_t kMaxCallers = 48;
std::uintptr_t g_callers[kMaxCallers]{};
std::atomic<int> g_callerCount{ 0 };

void RecordCaller()
{
    const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    std::uintptr_t rva = ret - g_moduleBase;
    // 只记录落在 .text 里的地址，过滤掉噪声。
    if (!g_moduleBase || rva < 0x1000 || rva > 0xc71000) return;
    const int n = g_callerCount.load(std::memory_order_relaxed);
    if (n >= kMaxCallers) return;
    for (int i = 0; i < n; ++i) {
        if (g_callers[i] == rva) return;  // 已记录过
    }
    g_callers[n] = rva;
    g_callerCount.fetch_add(1, std::memory_order_relaxed);
    INFO("caller of GetResolveLevel: +{:X}", rva);
}

// 注意：detour 绝不在运行时写游戏对象内存。GetResolveLevel 会被通用 thunk（4849C0）
// 用任意 Actor 子类（敌人、随从同样继承 Actor 并实现这个虚函数）的 this 调用，
// 虚表槽 0x168 对它们全部指向同一个函数，靠槽位无法区分英雄。此前一版在
// "槽位对得上"时往 self+0x1328 写 4 字节，命中非英雄对象就是堆破坏，症状是
// 读档/进城时闪退。"满级后经验不再增长"改由游戏原生的 XP clamp 完成：保留
// cmovb，XP 封顶到阈值表最后一项（数据表已补到 8 项、末项 60），不做直通 patch。
float GetLevelDetour(void* self)
{
    const std::uint64_t hit = ++g_hits;
    RecordCaller();
    if (!self || !g_original) return 0.0f;

    bool special = false;
    bool haveId = false;
    std::uint32_t xp = 0;
    char id[64] = {};
    if (!TryReadActor(self, special, id, haveId, xp) || special) {
        return g_original(self);
    }

    EnsureLiveThresholds();
    const int cap = haveId ? CapForClass(g_caps, id) : kDefaultCap;

    // 只读：按职业上限截断"返回的等级"，绝不修改 self 的任何字段。
    // XP 封顶由游戏原生的 cmovb 完成（阈值表由 MOD 数据补到 8 项、末项 60）。

    // 极端 XP 不参与插值，直接按上限返回，避免减法/索引在异常存档下回绕。
    const float level = xp > kXpSanityLimit
        ? static_cast<float>(cap)
        : ComputeLevel(xp, g_thresholds, cap);
    const int intLevel = static_cast<int>(level);

    // 原版 XP 上限是 48；超过它就说明 XP 截断补丁确实生效。前 32 条完整记录，便于排错。
    if (xp > kVanillaThresholds[std::size(kVanillaThresholds) - 1]) {
        if (++g_aboveVanilla <= 32) {
            INFO("XP above vanilla: class={} xp={} cap={} level={:.3f} intLevel={}",
                haveId ? id : "?", xp, cap, level, intLevel);
        }
    }
    if (level >= static_cast<float>(cap)) {
        if (++g_clamped <= 16) {
            INFO("cap hit: class={} xp={} cap={} level={:.2f}", haveId ? id : "?", xp, cap, level);
        }
    } else if (hit <= 8) {
        INFO("resolve level: class={} xp={} cap={} level={:.2f}", haveId ? id : "?", xp, cap, level);
    }
    return level;
}

}  // namespace

bool Install(const CapMap& caps)
{
    int maxCap = kDefaultCap;
    for (const auto& [id, cap] : caps) {
        if (cap > maxCap) maxCap = cap;
    }
    if (maxCap <= kDefaultCap) {
        INFO("no level_cap above {} in hero info files; game left untouched", kDefaultCap);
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
    auto* const levelSite = FindUnique(textPtr, textSize,
        kGetLevelPattern.data(), kGetLevelPattern.size(), "GetResolveLevel");
    auto* const clampSite = FindUnique(textPtr, textSize,
        kClampPattern.data(), kClampPattern.size(), "RaidFinish XpClamp");
    auto* const iconSite = FindUnique(textPtr, textSize,
        kIconLoopPattern.data(), kIconLoopPattern.size(), "ResolveLevelIconLoop");
    auto* const changeSite = FindUnique(textPtr, textSize,
        kLevelChangePattern.data(), kLevelChangePattern.size(), "LevelChangeCheck");
    auto* const rosterSite = FindUnique(textPtr, textSize,
        kRosterLoopPattern.data(), kRosterLoopPattern.size(), "RosterElementResLoop");
    auto* const lootSite = FindUnique(textPtr, textSize,
        kLootLevelPattern.data(), kLootLevelPattern.size(), "LootLevelFilter");
    auto* const lootSelectSite = reinterpret_cast<std::uint8_t*>(base + kRvaLootSelect);
    if (!levelSite || !clampSite || !iconSite || !changeSite || !rosterSite || !lootSite) {
        WARN("Incompatible game version, NOT patching");
        return false;
    }

    // 全有或全无：所有校验先过，再写任何字节。
    const auto levelAddr = reinterpret_cast<std::uintptr_t>(levelSite);
    const auto clampAddr = reinterpret_cast<std::uintptr_t>(clampSite);
    const auto levelRva = levelAddr - base;
    const auto clampRva = clampAddr - base;
    bool verified = std::memcmp(levelSite, kStolenBytes.data(), kStolenBytes.size()) == 0;
    if (!verified) WARN("V1 stolen prologue mismatch at +{:X}", levelRva);
    verified = verified && std::memcmp(clampSite + kClampOffset,
        kExpectedClamp.data(), kExpectedClamp.size()) == 0;
    if (!verified) WARN("V2 XP clamp bytes mismatch at +{:X}", clampRva);

    // 同一性：英雄虚表槽位必须指向我们找到的函数。
    std::uintptr_t slot = 0;
    const bool vtableOk = TryReadVtableSlot(base, slot) && slot == levelAddr;
    if (!vtableOk) WARN("V3 Hero vtable slot 0x168 != GetResolveLevel (+{:X} vs +{:X})",
        slot ? slot - base : 0, levelRva);

    const std::uint32_t* liveBegin = nullptr;
    std::size_t liveCount = 0;
    const bool thresholdsOk = TryReadThresholdRange(base, liveBegin, liveCount);
    if (!thresholdsOk) WARN("V4 cannot read live resolve_level_thresholds; using vanilla table");

    const bool changeJumpOk = std::memcmp(changeSite + kLevelChangeJumpOffset,
        kLevelChangePattern.data() + kLevelChangeJumpOffset, kLevelChangePatch.size()) == 0;
    if (!changeJumpOk) WARN("V7 level-change jump bytes mismatch; NOT patching");

    const bool lootJaOk = std::memcmp(lootSite + kLootJaOffset,
        kLootJaExpected.data(), kLootJaExpected.size()) == 0;
    if (!lootJaOk) WARN("V10 loot level-filter ja bytes mismatch; NOT patching");

    const bool lootSelectOk = std::memcmp(lootSelectSite,
        kLootSelectStolen.data(), kLootSelectStolen.size()) == 0;
    if (!lootSelectOk) WARN("V12 loot select prologue mismatch at +{:X}; NOT patching", kRvaLootSelect);

    if (!verified || !vtableOk || !changeJumpOk || !lootJaOk || !lootSelectOk) {
        WARN("verification failed; NOT patching");
        return false;
    }

    g_caps = caps;
    g_moduleBase = base;
    g_maxCap = maxCap;
    g_thresholds = BuildThresholds(liveBegin, liveCount, maxCap);

    g_original = dku::Hook::write_detour<6>(levelAddr, &GetLevelDetour);
    if (!g_original) {
        WARN("write_detour failed; NOT patching XP clamp");
        return false;
    }

    g_lootSelectOriginal = dku::Hook::write_detour<kLootSelectStolen.size()>(
        reinterpret_cast<std::uintptr_t>(lootSelectSite), &LootSelectDetour);
    if (!g_lootSelectOriginal) {
        WARN("loot select write_detour failed; high-level dungeon crash may persist");
        return false;
    }
    if (!InstallLootEmptyGuard()) {
        WARN("loot empty-guard failed; high-level dungeon crash may persist");
        return false;
    }

    // 原生 XP clamp 保留不动（见 kExpectedClamp 处的说明）：不写这个站点。
    const std::uint8_t iconBound = kIconBoundValue;
    const std::uint8_t rosterBound = kRosterBoundValue;
    dku::Hook::WriteData(iconSite + kIconBoundOffset, &iconBound, 1);
    dku::Hook::WriteData(rosterSite + kRosterBoundOffset, &rosterBound, 1);
    dku::Hook::WriteData(changeSite + kLevelChangeJumpOffset,
        kLevelChangePatch.data(), kLevelChangePatch.size());
    dku::Hook::WriteData(lootSite + kLootJaOffset, kLootJaPatch.data(), kLootJaPatch.size());
    ::FlushInstructionCache(::GetCurrentProcess(), iconSite + kIconBoundOffset, 1);
    ::FlushInstructionCache(::GetCurrentProcess(), rosterSite + kRosterBoundOffset, 1);
    ::FlushInstructionCache(::GetCurrentProcess(), changeSite + kLevelChangeJumpOffset,
        kLevelChangePatch.size());
    ::FlushInstructionCache(::GetCurrentProcess(), lootSite + kLootJaOffset, kLootJaPatch.size());
    const bool iconVerified = iconSite[kIconBoundOffset] == iconBound;
    const bool rosterVerified = rosterSite[kRosterBoundOffset] == rosterBound;
    const bool changeVerified = std::memcmp(changeSite + kLevelChangeJumpOffset,
        kLevelChangePatch.data(), kLevelChangePatch.size()) == 0;
    const bool lootVerified = std::memcmp(lootSite + kLootJaOffset,
        kLootJaPatch.data(), kLootJaPatch.size()) == 0;
    if (!iconVerified) WARN("V6 icon loop writeback mismatch; level 7+ icons may not load");
    if (!rosterVerified) WARN("V9 roster res loop writeback mismatch; level 7+ 名册底图可能越界");
    if (!changeVerified) WARN("V8 level-change jump writeback mismatch; skill/UI refresh may be skipped");
    if (!lootVerified) WARN("V11 loot level-filter writeback mismatch; high-level dungeon crash may persist");

    INFO("installed: GetResolveLevel +{:X}, XP clamp NATIVE +{:X} (untouched), icon loop +{:X} (bound={}, writeback={}), roster res loop +{:X} (bound={}, writeback={}), level-change +{:X} (writeback={}), loot level-filter +{:X} (writeback={}), loot select +{:X} (detour={}), maxCap={}, thresholds={}",
        levelRva, clampRva, iconSite - textPtr + (text - base), iconBound,
        iconVerified, rosterSite - textPtr + (text - base), rosterBound, rosterVerified,
        changeSite - textPtr + (text - base) + kLevelChangeJumpOffset,
        changeVerified, lootSite - textPtr + (text - base) + kLootJaOffset,
        lootVerified, kRvaLootSelect, static_cast<bool>(g_lootSelectOriginal),
        maxCap, g_thresholds.size());
    return true;
}

}  // namespace HeroLevelCap::Hooks
