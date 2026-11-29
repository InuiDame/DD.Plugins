#include "TrayIcons.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace HeroAura::TrayIcons {
namespace {

using namespace DKUtil::Alias;

// 6FF7FB / 6FF829：GetBattleModifierBuffInstanceList 里两次查表，E8 的 rel32 通配。
constexpr std::uint8_t kBuffCallPattern[] = {
    0x48, 0x8B, 0x0B, 0x8B, 0x89, 0x40, 0x01, 0x00, 0x00, 0xE8, 0, 0, 0, 0,
    0x48, 0x85, 0xC0, 0x74, 0x0F, 0x48, 0x8D, 0x90, 0x30, 0x11, 0x00, 0x00,
};
constexpr std::uint8_t kDebuffCallPattern[] = {
    0x48, 0x8B, 0x0B, 0x8B, 0x89, 0x40, 0x01, 0x00, 0x00, 0xE8, 0, 0, 0, 0,
    0x48, 0x85, 0xC0, 0x74, 0x0F, 0x48, 0x8D, 0x90, 0x40, 0x11, 0x00, 0x00,
};
constexpr std::size_t kCallOffset = 9;
constexpr std::size_t kPatternSize = sizeof(kBuffCallPattern);

// 385ED0 CreateImage(int* out4, const char* path, int flags)，disp 通配。
constexpr std::uint8_t kCreateImagePattern[] = {
    0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x60, 0x48, 0x8B, 0x05,
    0xFF, 0xFF, 0xFF, 0xFF, 0x48, 0x33, 0xC4, 0x48, 0x89, 0x44, 0x24, 0x58, 0x48, 0x8B, 0xFA,
};
constexpr std::uint8_t kCreateImageMask[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};
constexpr std::ptrdiff_t kOffBuffIcon = 0x1130;   // MonsterClass 存的图标句柄对
constexpr std::ptrdiff_t kOffDebuffIcon = 0x1140;
constexpr std::ptrdiff_t kOffOverlayIcon = 0x1150;
// 4DD420 还会读 +0x1258/+0x12D8/+0x1358 的 0x80 字节路径字符串；旧版 0x1180 会越界读导致闪退。
constexpr std::size_t kFakeClassSize = 0x1500;
// 路径字符串槽（4DD420 用 strncmp 与默认字符串比较）。
constexpr std::ptrdiff_t kOffBuffPath = 0x1258;
constexpr std::ptrdiff_t kOffDebuffPath = 0x12D8;
constexpr std::ptrdiff_t kOffOverlayPath = 0x1358;
constexpr std::size_t kIconPairSize = 0x10;

using LookupFn = void* (*)(int hash);
using CreateImageFn = void* (*)(void* out, const char* path, int flags);

LookupFn g_originalLookup = nullptr;
CreateImageFn g_createImage = nullptr;
AuraMap g_rules;
std::mutex g_mutex;
std::unordered_map<std::uint32_t, void*> g_fakes;
std::atomic<std::uint64_t> g_created{ 0 };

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
        WARN("{}: pattern not found; hero tray icons disabled", tag);
    } else if (count > 1) {
        WARN("{}: ambiguous ({} hits); hero tray icons disabled", tag, count);
    }
    return count == 1 ? first : nullptr;
}

bool CallTargets(const std::uint8_t* site, std::uintptr_t expected)
{
    const auto rel = *reinterpret_cast<const std::int32_t*>(site + 1);
    return reinterpret_cast<std::uintptr_t>(site) + 5 + rel == expected;
}

// write_call_ex 注入的调用链栈可能与 16 字节边界错位；volatile 数组禁止编译器
// 生成要求 16 对齐的 movaps，逐 dword 读写，避免 0xC0000005。
void LoadIcon(void* fake, std::ptrdiff_t offset, const char* path)
{
    volatile std::uint32_t pair[4] = { 0, 0, 0, 0 };
    g_createImage(const_cast<std::uint32_t*>(pair), path, 0);
    volatile auto* dst = reinterpret_cast<volatile std::uint32_t*>(
        static_cast<std::uint8_t*>(fake) + offset);
    for (std::size_t i = 0; i < 4; ++i) dst[i] = pair[i];
    INFO("tray icon load: off=0x{:X} a={} b={} path={}", offset, pair[0], pair[1], path);
}

// 由 write_call_ex 顶替 6FF7FB / 6FF829 处的两次 4DE3E0 调用，参数/返回值保持一致。
void* HeroLookup(int hash)
{
    const auto key = static_cast<std::uint32_t>(hash);

    // 无条件入口日志（前 8 次）：查表 hash = buff_instance->source_class_id，
    // 不是英雄职业 hash；这里只观察游戏实际传入的值。
    static std::atomic<int> calls{ 0 };
    if (calls.fetch_add(1, std::memory_order_relaxed) < 8) {
        INFO("hero tray lookup called: hash={:08X}", key);
    }

    void* result = g_originalLookup ? g_originalLookup(hash) : nullptr;

    // 英雄光环的 buff source_class_id 是施加者 RaidDisplay 的 class hash（实测 E62BFD75），
    // 它会在 class 注册表里命中（4DE3E0 比较 +0xCC），但该 class 不是 MonsterClass，
    // +0x1130/+0x1140 没有 battle_modifier 图标句柄对，所以图标不显示。
    // 判定：命中但图标句柄对全 0（或压根没命中）→ 用我们加载了英雄图标的假类顶替。
    constexpr std::uint32_t kHeroSourceHash = 0xE62BFD75;
    bool needFake = false;
    if (!result) {
        needFake = true;
    } else if (key == kHeroSourceHash) {
        needFake = true;
    } else {
        const auto* pair = reinterpret_cast<const std::uint32_t*>(
            static_cast<const std::uint8_t*>(result) + kOffBuffIcon);
        needFake = (pair[0] == 0 && pair[1] == 0 && pair[2] == 0 && pair[3] == 0);
    }
    static std::atomic<int> intercepted{ 0 };
    if (needFake && intercepted.fetch_add(1, std::memory_order_relaxed) < 8) {
        INFO("hero tray intercepted: hash={:08X} hit={} fake={}", key, result != nullptr, needFake);
    }
    if (!needFake) return result;  // 真正的怪物职业 class 走原样
    if (!g_createImage || key == 0) return nullptr;

    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_fakes.find(key);
    if (found != g_fakes.end()) return found->second;

    // 关键修正：查表 hash 是 buff_instance->source_class_id，即施加者 class 的 hash。
    // 英雄光环的施加者是 RaidDisplay，source_class_id 是它的 class hash（实测 E62BFD75），
    // 不是英雄职业 hash，所以不能用 HashId(id) == key 匹配。
    // tray 20/21 只对 battle_modifier 组的 buff 查表；怪物来源的都能在怪物表命中、走不到这里，
    // 所以凡是 miss 的都属于英雄光环，直接用配置了光环的英雄职业图标。
    std::string classId;
    for (const auto& [id, aura] : g_rules) {
        if (!aura.empty()) {
            classId = id;
            break;
        }
    }
    if (classId.empty()) return nullptr;

    void* fake = ::VirtualAlloc(nullptr, kFakeClassSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!fake) return nullptr;
    std::memset(fake, 0, kFakeClassSize);

    // 4DD420 会在路径与游戏默认字符串不同时直接使用 +0x1130 的图标句柄。
    // 写一个非空且不可能等于默认值的路径，确保走"使用已加载句柄"分支。
    std::snprintf(reinterpret_cast<char*>(static_cast<std::uint8_t*>(fake) + kOffBuffPath), 0x7F,
        "heroes/%s/ui/battle_modifier_buff.png", classId.c_str());
    std::snprintf(reinterpret_cast<char*>(static_cast<std::uint8_t*>(fake) + kOffDebuffPath), 0x7F,
        "heroes/%s/ui/battle_modifier_debuff.png", classId.c_str());
    std::snprintf(reinterpret_cast<char*>(static_cast<std::uint8_t*>(fake) + kOffOverlayPath), 0x7F,
        "heroes/%s/ui/skill_overlay.png", classId.c_str());

    char path[260] = {};
    const int n = std::snprintf(path, sizeof(path), "heroes/%s/ui/%s", classId.c_str(), classId.c_str());
    if (n <= 0 || n >= static_cast<int>(sizeof(path))) {
        ::VirtualFree(fake, 0, MEM_RELEASE);
        return nullptr;
    }
    const std::size_t prefixLen = static_cast<std::size_t>(n);
    const std::size_t remain = sizeof(path) - prefixLen;
    std::snprintf(path + prefixLen, remain, ".tray_battle_modifier_buff.png");
    LoadIcon(fake, kOffBuffIcon, path);
    std::snprintf(path + prefixLen, remain, ".tray_battle_modifier_debuff.png");
    LoadIcon(fake, kOffDebuffIcon, path);
    std::snprintf(path + prefixLen, remain, ".skill_overlay_battle_modifier.png");
    LoadIcon(fake, kOffOverlayIcon, path);

    g_fakes[key] = fake;
    ++g_created;
    INFO("hero tray icon loaded: hash={:08X} class={} prefix=heroes/{}/ui/{}",
        key, classId, classId, classId);
    return fake;
}

}  // namespace

bool Install(const AuraMap& rules, std::uintptr_t base)
{
    g_rules = rules;
    auto module = DKUtil::Hook::Module{ base };
    const auto [text, textSize] = module.section(DKUtil::Hook::Module::Section::textx);
    const auto* textPtr = reinterpret_cast<const std::uint8_t*>(text);

    std::array<std::uint8_t, kPatternSize> mask{};
    mask.fill(0xFF);
    for (std::size_t i = 0; i < 4; ++i) mask[kCallOffset + 1 + i] = 0x00;

    auto* buffSite = FindUnique(textPtr, textSize, kBuffCallPattern, mask.data(), kPatternSize, "BuffTrayClassLookup");
    auto* debuffSite = FindUnique(textPtr, textSize, kDebuffCallPattern, mask.data(), kPatternSize, "DebuffTrayClassLookup");
    auto* createSite = FindUnique(textPtr, textSize, kCreateImagePattern, kCreateImageMask,
        sizeof(kCreateImagePattern), "CreateImage");
    if (!buffSite || !debuffSite || !createSite) return false;

    std::uintptr_t lookupAddr = 0;
    {
        const auto rel = *reinterpret_cast<const std::int32_t*>(buffSite + kCallOffset + 1);
        lookupAddr = reinterpret_cast<std::uintptr_t>(buffSite + kCallOffset) + 5 + rel;
    }
    if (!CallTargets(debuffSite + kCallOffset, lookupAddr)) {
        WARN("two tray lookups target different functions; hero tray icons disabled");
        return false;
    }

    g_createImage = reinterpret_cast<CreateImageFn>(reinterpret_cast<std::uintptr_t>(createSite));

    // 只替换这两个调用点，不动 4DE3E0 本体（它的首指令是 rip 相对，不能偷）。
    // 不要保留 R9：MakeNonVolatilePatch(R9) 生成 push r9（8 字节），会让进入 HeroLookup
    // 时 rsp 从 16 对齐变成 8 对齐，破坏栈 cookie（实测 fastfail(2)）。
    // 但 write_call_ex 不允许两个 preserve 参数都为空（断言 "empty flags"）。
    // 改用 SIMD::XMM6：SIMD 补丁用 sub rsp,0x10（16 的倍数）保存 XMM，保持栈对齐；
    // XMM6 是 win64 非易失寄存器，DKUtil 会在 hook 前后完整保存/恢复。
    // 反汇编确认 6FF7F2..6FF84B 调用点之后并不使用 R9（tray 类型早已存入 rbp）。
    g_originalLookup = dku::Hook::write_call_ex<5>(
        reinterpret_cast<std::uintptr_t>(buffSite + kCallOffset), &HeroLookup,
        dku::Hook::Register::NONE, dku::Hook::SIMD::XMM6);
    dku::Hook::write_call_ex<5>(
        reinterpret_cast<std::uintptr_t>(debuffSite + kCallOffset), &HeroLookup,
        dku::Hook::Register::NONE, dku::Hook::SIMD::XMM6);
    if (!g_originalLookup) {
        WARN("write_call_ex failed; hero tray icons disabled");
        return false;
    }

    // 验证两个调用点的首字节确实被改成 E9（DKUtil cave hook 的 jmp），
    // 而不是仍是原始 E8 call——write_call_ex 有时返回非空但没真正改写。
    const auto buffOp = *(buffSite + kCallOffset);
    const auto debuffOp = *(debuffSite + kCallOffset);
    INFO("tray hook bytes: buff={:02X} debuff={:02X} (E9=hooked, E8=original)", buffOp, debuffOp);
    if (buffOp != 0xE9 || debuffOp != 0xE9) {
        WARN("tray call sites not patched; hero tray icons disabled");
        return false;
    }

    INFO("hero tray icons enabled: lookup +{:X}, CreateImage +{:X}, call sites +{:X}/+{:X}",
        lookupAddr - base,
        reinterpret_cast<std::uintptr_t>(createSite) - base,
        reinterpret_cast<std::uintptr_t>(buffSite + kCallOffset) - base,
        reinterpret_cast<std::uintptr_t>(debuffSite + kCallOffset) - base);
    return true;
}

}  // namespace HeroAura::TrayIcons
