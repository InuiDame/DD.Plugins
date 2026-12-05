#include "Hooks.h"
#include "ModOrder.h"

#include <array>
#include <atomic>
#include <cstring>
#include <intrin.h>

namespace HeroAura::Hooks {
namespace {

using namespace DKUtil::Alias;

// 基准：_windows/win64/Darkest.exe SHA1 9db2d73b89aa034e2055df65a139403e18df641f
// 这里校验的是「关系」：两个光环调用点确实调到同一个施加函数，且该函数由 MonsterClass
// 的 +0xFA0/+0xFB8 向量驱动。版本变了关系还在就能继续用，关系坏了就一个字节不写。
constexpr std::uint8_t kApplyPattern[] = {
    0x48, 0x89, 0x5C, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56, 0x48, 0x81, 0xEC, 0x40, 0x04, 0x00, 0x00,
    0x48, 0x8B, 0x05, 0xFF, 0xFF, 0xFF, 0xFF, 0x48, 0x33, 0xC4, 0x48, 0x89, 0x84, 0x24, 0x30, 0x04, 0x00, 0x00,
};
constexpr std::uint8_t kApplyMask[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};
// 偷 6 字节：mov [rsp+18h],rbx (5) + push rsi (1)，两条完整指令，不含相对跳转。
constexpr std::array<std::uint8_t, 6> kStolen{ 0x48, 0x89, 0x5C, 0x24, 0x18, 0x56 };

// 767FE0：lea r8,[class+0FB8] ... call apply；call 在模式内偏移 17。
constexpr std::uint8_t kHostileAuraPattern[] = {
    0x4D, 0x8D, 0x85, 0xB8, 0x0F, 0x00, 0x00, 0x48, 0x8B, 0x13,
    0x48, 0x8D, 0x8D, 0x60, 0x0D, 0x00, 0x00, 0xE8, 0, 0, 0, 0,
};
constexpr std::size_t kHostileCallOffset = 17;
constexpr std::size_t kHostilePatternSize = sizeof(kHostileAuraPattern);

// 768025：lea r8,[class+0FA0] ... call apply；call 在模式内偏移 18。
constexpr std::uint8_t kFriendlyAuraPattern[] = {
    0x4D, 0x8D, 0x85, 0xA0, 0x0F, 0x00, 0x00, 0x49, 0x8B, 0x14, 0xD9,
    0x48, 0x8D, 0x8D, 0x60, 0x0D, 0x00, 0x00, 0xE8, 0, 0, 0, 0,
};
constexpr std::size_t kFriendlyCallOffset = 18;
constexpr std::size_t kFriendlyPatternSize = sizeof(kFriendlyAuraPattern);

// 775487：mov r15,[rip+...] ; 这个 rip 相对量必须指向 Raid::Current。
constexpr std::uint8_t kRaidPattern[] = {
    0x4C, 0x8B, 0x3D, 0xFF, 0xFF, 0xFF, 0xFF, 0x45, 0x33, 0xE4,
    0x4C, 0x89, 0x65, 0x0F, 0x48, 0x8D,
};
constexpr std::uint8_t kRaidMask[] = {
    0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};
constexpr std::size_t kRvaRaidCurrent = 0x118E2C8;

// Raid 内嵌 Battle：英雄表 +8，怪物表 +0x48D0；Actor 的 buff 组 +0x460。
constexpr std::ptrdiff_t kOffRaidHeroes = 0x08;
constexpr std::ptrdiff_t kOffRaidMonsters = 0x48D0;
constexpr std::ptrdiff_t kOffBuffGroup = 0x460;
constexpr std::size_t kGroupEntrySize = 0x418;
constexpr std::ptrdiff_t kInstSource = 0x54;    // Instance 从 GroupEntry+8 开始
constexpr std::ptrdiff_t kInstIdHash = 0xA4;
constexpr std::int32_t kBuffSourceBattleModifier = 25;
constexpr std::size_t kMaxActorEntries = 256;

using ApplyFn = void (*)(void* ctx, void* target, void* ids);

ApplyFn g_original = nullptr;
std::uintptr_t g_base = 0;
std::uintptr_t g_hostileRetRva = 0;
std::uintptr_t g_friendlyRetRva = 0;
AuraMap g_rules;
std::wstring g_gameRoot;
std::uint64_t g_rulesSig = 0;      // 上次扫描时的 applied 列表签名；0=未扫过
bool g_rulesFromGame = false;       // 是否按存档 mod 顺序重扫过
Config::Data g_cfg;
std::atomic<bool> g_busy{ false };
std::atomic<std::uint64_t> g_applications{ 0 };
std::atomic<std::uint64_t> g_applied{ 0 };
std::atomic<std::uint64_t> g_skipped{ 0 };

std::uint8_t* FindUnique(const std::uint8_t* text, std::size_t size,
    const std::uint8_t* pattern, const std::uint8_t* mask, std::size_t length, const char* tag)
{
    if (!text || length == 0 || length > size) return nullptr;
    const std::uint8_t* end = text + size - length;
    std::size_t count = 0;
    std::uint8_t* first = nullptr;
    for (const std::uint8_t* p = text; p <= end; ++p) {
        bool match = true;
        for (std::size_t i = 0; i < length; ++i) {
            if (mask[i] && p[i] != pattern[i]) {
                match = false;
                break;
            }
        }
        if (!match) continue;
        ++count;
        if (count == 1) first = const_cast<std::uint8_t*>(p);
        if (count > 1) break;
    }
    if (count == 0) {
        WARN("{}: pattern not found; NOT patching", tag);
    } else if (count > 1) {
        WARN("{}: ambiguous ({} hits); NOT patching", tag, count);
    }
    return count == 1 ? first : nullptr;
}

bool CallTargets(const std::uint8_t* site, std::size_t relOffset, std::uintptr_t expected)
{
    const auto rel = *reinterpret_cast<const std::int32_t*>(site + relOffset);
    const auto target = reinterpret_cast<std::uintptr_t>(site) + relOffset + 4 + rel;
    return target == expected;
}

// 以下三个 helper 只含 POD，可以在里面用 SEH 读游戏内存；有 C++ 对象的函数里一律不用 __try。
bool ReadRaid(void*& raid)
{
    raid = nullptr;
    __try {
        raid = *reinterpret_cast<void**>(g_base + kRvaRaidCurrent);
        return raid != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        raid = nullptr;
        return false;
    }
}

bool ReadRange(std::uintptr_t address, std::uint8_t*& begin, std::uint8_t*& end)
{
    begin = end = nullptr;
    __try {
        begin = *reinterpret_cast<std::uint8_t**>(address);
        end = *reinterpret_cast<std::uint8_t**>(address + sizeof(void*));
        if (!begin || end < begin) return false;
        return static_cast<std::size_t>(end - begin) <= kMaxActorEntries * sizeof(void*);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        begin = end = nullptr;
        return false;
    }
}

// 已经带 source=25 且 id 哈希相同的 buff 不再重复加：光环每回合都跑，这里必须幂等。
bool HasBattleModifierBuff(const void* actor, std::uint32_t hash)
{
    if (!actor) return false;
    __try {
        auto* base = const_cast<std::uint8_t*>(static_cast<const std::uint8_t*>(actor)) + kOffBuffGroup;
        auto* first = *reinterpret_cast<std::uint8_t**>(base);
        auto* last = *reinterpret_cast<std::uint8_t**>(base + sizeof(void*));
        if (!first || last < first) return false;
        const std::size_t bytes = static_cast<std::size_t>(last - first);
        if (bytes % kGroupEntrySize != 0 || bytes / kGroupEntrySize > kMaxActorEntries) return false;
        for (auto* entry = first; entry < last; entry += kGroupEntrySize) {
            const auto* inst = entry + 0x08;
            if (*reinterpret_cast<const std::int32_t*>(inst + kInstSource) != kBuffSourceBattleModifier) continue;
            if (*reinterpret_cast<const std::uint32_t*>(inst + kInstIdHash) == hash) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return false;
}

void ApplyIds(const std::vector<std::uint32_t>& ids, void* ctx, void* source, bool toHeroes,
    bool excludeSelf, const char* kind, std::uint8_t* heroBegin, std::uint8_t* heroEnd,
    std::uint8_t* monsterBegin, std::uint8_t* monsterEnd)
{
    if (ids.empty()) return;
    std::uint8_t* targetBegin = toHeroes ? heroBegin : monsterBegin;
    std::uint8_t* targetEnd = toHeroes ? heroEnd : monsterEnd;

    for (const std::uint32_t hash : ids) {
        for (auto* it = targetBegin; it < targetEnd; it += sizeof(void*)) {
            void* target = *reinterpret_cast<void**>(it);
            if (!target || (excludeSelf && target == source)) continue;
            if (HasBattleModifierBuff(target, hash)) {
                ++g_skipped;
                continue;
            }
            // 游戏把第三个参数当 std::vector<uint32>*（读 [r8]/[r8+8] 取 begin/end），
            // 只读不分配；传 vector 对象地址，不能传 data()。
            std::vector<std::uint32_t> one{ hash };
            // ctx 必须原样透传：76C390 会解引用它并调用虚函数 +0x28/+0x30 取 source class/guid。
            // 早期版本传 &source（栈上的 hero 指针），虚函数语义完全不同，加出的 buff 带垃圾
            // source，随后触发 0xC0000005 / 栈校验失败。这里用 detour 收到的游戏真实 ctx。
            g_original(ctx, target, &one);
            ++g_applied;
            if (g_applied <= 16) {
                INFO("hero aura {} applied: hash={:08X} target={:p} source={:p} side={} (call returned)",
                    kind, hash, target, source, toHeroes ? "heroes" : "monsters");
            }
        }
    }
}

// 读档后 applied_ugcs_1_0 才有内容。签名变化时按游戏真实 mod 加载顺序重扫规则：
// 本体最先，mod 按列表顺序，文件级 last-wins（下面的覆盖上面的）。
// 只在 detour 内、g_busy 持锁时调用，单线程；失败则保留启动期兜底规则。
bool RefreshRulesFromGameRoot(std::uintptr_t base)
{
    const std::uint64_t sig = ModOrder::Signature(base);
    if (sig == 0) return false;              // 存档外或读不到，保持现状
    if (g_rulesFromGame && sig == g_rulesSig) return false;  // 列表没变

    auto mods = ModOrder::Read(base);
    if (!mods.ok || mods.dirs.empty()) return false;

    AuraMap fresh;
    try {
        LoadRulesOrdered(g_gameRoot, mods.dirs, fresh);
    } catch (...) {
        WARN("ordered rules scan threw; keeping previous rules");
        return false;
    }
    g_rules = std::move(fresh);
    g_rulesSig = sig;
    g_rulesFromGame = true;
    std::size_t withAura = 0;
    for (const auto& [id, aura] : g_rules) {
        if (!aura.empty()) ++withAura;
    }
    INFO("rules refreshed by mod load order: {} mods, {} classes, {} with aura",
        mods.dirs.size(), g_rules.size(), withAura);
    return true;
}

void ApplyHeroAuras(void* ctx)
{
    if (!g_original || !g_base) return;
    RefreshRulesFromGameRoot(g_base);
    if (g_rules.empty()) return;

    void* raid = nullptr;
    if (!ReadRaid(raid)) return;

    std::uint8_t* heroBegin = nullptr;
    std::uint8_t* heroEnd = nullptr;
    std::uint8_t* monsterBegin = nullptr;
    std::uint8_t* monsterEnd = nullptr;
    if (!ReadRange(reinterpret_cast<std::uintptr_t>(raid) + kOffRaidHeroes, heroBegin, heroEnd) ||
        !ReadRange(reinterpret_cast<std::uintptr_t>(raid) + kOffRaidMonsters, monsterBegin, monsterEnd)) {
        return;
    }

    ++g_applications;
    for (auto* it = heroBegin; it < heroEnd; it += sizeof(void*)) {
        void* hero = *reinterpret_cast<void**>(it);
        if (!hero) continue;
        char id[64] = {};
        if (!ReadClassId(hero, id)) continue;
        const auto found = g_rules.find(Lower(id));
        if (found == g_rules.end() || found->second.empty()) continue;

        // .living_other_enemy_buffs：默认给其他英雄（友方光环），原版怪物版排除自己。
        ApplyIds(found->second.friendly, ctx, hero,
            g_cfg.friendlyTarget == Config::TargetSide::Heroes,
            !g_cfg.includeSelf, "friendly", heroBegin, heroEnd, monsterBegin, monsterEnd);

        // .living_hero_buff_instance_ids：默认给战斗怪物（敌方光环）。
        ApplyIds(found->second.hostile, ctx, hero,
            g_cfg.hostileTarget == Config::TargetSide::Heroes,
            false, "hostile", heroBegin, heroEnd, monsterBegin, monsterEnd);
    }
}

void ApplyDetour(void* ctx, void* target, void* ids)
{
    // 只认怪物光环内部的两个调用点，别的地方（effect、饰品……）完全不碰。
    const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - g_base;
    if (!g_busy.load(std::memory_order_relaxed) &&
        (ret == g_hostileRetRva || ret == g_friendlyRetRva)) {
        g_busy.store(true, std::memory_order_relaxed);
        ApplyHeroAuras(ctx);
        g_busy.store(false, std::memory_order_relaxed);
    }
    if (g_original) g_original(ctx, target, ids);
}

}  // namespace

bool Install(const AuraMap& rules, const Config::Data& cfg, std::uintptr_t base,
    const std::wstring& gameRoot)
{
    g_rules = rules;
    g_cfg = cfg;
    g_base = base;
    g_gameRoot = gameRoot;

    auto module = DKUtil::Hook::Module{ base };
    const auto [text, textSize] = module.section(DKUtil::Hook::Module::Section::textx);
    const auto* textPtr = reinterpret_cast<const std::uint8_t*>(text);

    // 两个 aura 模式的 E8 固定、紧跟的 rel32 通配；两个模式的 E8 偏移不同，掩码要分开做。
    std::array<std::uint8_t, kHostilePatternSize> hostileMask{};
    std::array<std::uint8_t, kFriendlyPatternSize> friendlyMask{};
    hostileMask.fill(0xFF);
    friendlyMask.fill(0xFF);
    for (std::size_t i = 0; i < 4; ++i) {
        hostileMask[kHostileCallOffset + 1 + i] = 0x00;
        friendlyMask[kFriendlyCallOffset + 1 + i] = 0x00;
    }

    auto* apply = FindUnique(textPtr, textSize, kApplyPattern, kApplyMask, sizeof(kApplyPattern), "ApplyBattleModifierBuffs");
    auto* hostileSite = FindUnique(textPtr, textSize, kHostileAuraPattern, hostileMask.data(), kHostilePatternSize, "HostileAuraCall");
    auto* friendlySite = FindUnique(textPtr, textSize, kFriendlyAuraPattern, friendlyMask.data(), kFriendlyPatternSize, "FriendlyAuraCall");
    auto* raidSite = FindUnique(textPtr, textSize, kRaidPattern, kRaidMask, sizeof(kRaidPattern), "RaidCurrentRef");

    if (!apply || !hostileSite || !friendlySite || !raidSite) {
        WARN("incompatible game version; NOT patching");
        return false;
    }

    const auto applyAddr = reinterpret_cast<std::uintptr_t>(apply);
    const bool hostileOk = CallTargets(hostileSite + kHostileCallOffset, 1, applyAddr);
    const bool friendlyOk = CallTargets(friendlySite + kFriendlyCallOffset, 1, applyAddr);
    const bool raidOk = CallTargets(raidSite, 3, base + kRvaRaidCurrent);
    const bool stolenOk = std::memcmp(apply, kStolen.data(), kStolen.size()) == 0;
    if (!hostileOk) WARN("hostile aura call does not target apply function; NOT patching");
    if (!friendlyOk) WARN("friendly aura call does not target apply function; NOT patching");
    if (!raidOk) WARN("Raid::Current reference mismatch; NOT patching");
    if (!stolenOk) WARN("apply prologue bytes mismatch; NOT patching");
    if (!hostileOk || !friendlyOk || !raidOk || !stolenOk) return false;

    g_hostileRetRva = reinterpret_cast<std::uintptr_t>(hostileSite + kHostileCallOffset + 5) - base;
    g_friendlyRetRva = reinterpret_cast<std::uintptr_t>(friendlySite + kFriendlyCallOffset + 5) - base;

    g_original = dku::Hook::write_detour<kStolen.size()>(applyAddr, &ApplyDetour);
    if (!g_original) {
        WARN("write_detour failed; NOT patching");
        return false;
    }

    INFO("installed: apply +{:X} (stolen={}), hostile aura +{:X}, friendly aura +{:X}, Raid::Current +{:X}, classes={}",
        applyAddr - base, kStolen.size(),
        reinterpret_cast<std::uintptr_t>(hostileSite) - base,
        reinterpret_cast<std::uintptr_t>(friendlySite) - base,
        kRvaRaidCurrent, g_rules.size());
    return true;
}

}  // namespace HeroAura::Hooks
