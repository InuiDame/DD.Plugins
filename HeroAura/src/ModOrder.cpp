#include "ModOrder.h"
#include "Utf8Path.h"

#include <windows.h>

#include <cstring>

namespace HeroAura::ModOrder {
namespace {

// 布局常量与 DDCore core/src/game/layout.inc 一致（P3 探针实测核对过）：
//   UserServices      = imagebase + 0x118DFE8，解引用得到 UserServicesInterface*
//   AppliedUgcVector  = imagebase + 0x2A6D8C0，是 UGCIdList 里的 vector<UGCId>
//   UGCId             = 0xC0 字节：+0 name[0x80]，+0x80 source[0x40]
//   UserServices+0x20 = vector<UGC*>（已安装），UGC 对象 +0x20 path[0x200]，
//                       +0x620 UGCId（name/source 与启用表匹配用）
constexpr std::uint8_t kSig[] = {
    0x4C, 0x8B, 0x35, 0, 0, 0, 0, 0x33, 0xF6,
    0x48, 0x8B, 0x05, 0, 0, 0, 0,
    0x48, 0x8B, 0x15, 0, 0, 0, 0,
    0x48, 0x2B, 0xC2, 0x48, 0xC1, 0xF8, 0x06, 0x49, 0x0F, 0xAF, 0xC4, 0x85, 0xC0, 0x0F, 0x84,
};
constexpr std::size_t kUserServicesDisp = 3;   // 第一个 rip-relative 的 disp32
constexpr std::size_t kAppliedDisp = 19;       // 第三个 rip-relative 的 disp32
constexpr std::size_t kUserServicesDispEnd = kUserServicesDisp + 4;  // =7，指令末
constexpr std::size_t kAppliedDispEnd = kAppliedDisp + 4;            // =23

constexpr std::size_t kUgcIdSize = 0xC0;
constexpr std::size_t kUgcIdSource = 0x80;
constexpr std::size_t kUgcIdNameCap = 0x80;
constexpr std::size_t kUgcIdSourceCap = 0x40;
constexpr std::size_t kUgcListKeyOffset = 0x200;
constexpr std::size_t kUgcListKeyCap = 0x200;
constexpr std::size_t kUserServicesInstalled = 0x20;
constexpr std::size_t kUgcPath = 0x20;
constexpr std::size_t kUgcPathCap = 0x200;
constexpr std::size_t kUgcObjectId = 0x620;
constexpr std::size_t kMaxEntries = 2048;

bool ReadBytes(std::uintptr_t src, void* dst, std::size_t size)
{
    if (!src) return false;
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(src), size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReadFixedString(std::uintptr_t src, std::size_t capacity, std::string& out)
{
    char buffer[0x200] = {};
    if (capacity > sizeof(buffer) || !ReadBytes(src, buffer, capacity)) return false;
    const std::size_t length = strnlen(buffer, capacity);
    if (length == capacity) return false;
    out.assign(buffer, length);
    return true;
}

struct Vec {
    std::uintptr_t first;
    std::uintptr_t last;
    std::uintptr_t end;
};

bool ReadVec(std::uintptr_t address, std::size_t elementSize, Vec& out, std::size_t& count)
{
    if (!ReadBytes(address, &out, sizeof(out))) return false;
    if (!out.first && !out.last && !out.end) {
        count = 0;
        return true;
    }
    if (!out.first || out.last < out.first || out.end < out.last ||
        (out.last - out.first) % elementSize != 0) {
        return false;
    }
    count = (out.last - out.first) / elementSize;
    return count <= kMaxEntries;
}

std::wstring Decode(const std::string& text, UINT codepage)
{
    const DWORD flags = codepage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
    const int length = ::MultiByteToWideChar(codepage, flags, text.data(),
        static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    ::MultiByteToWideChar(codepage, flags, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

bool ResolveDirectory(const std::string& raw, const std::wstring& gameRoot, std::wstring& out)
{
    if (raw.empty()) return false;
    const bool absolute = raw.size() >= 2 && raw[1] == ':';
    for (UINT codepage : { static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP) }) {
        std::wstring path = Decode(raw, codepage);
        if (path.empty()) continue;
        for (auto& ch : path) {
            if (ch == L'/') ch = L'\\';
        }
        while (!path.empty() && path.back() == L'\\') path.pop_back();
        if (!absolute) path = gameRoot + L"\\" + path;
        const DWORD attr = ::GetFileAttributesW(path.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            out = std::move(path);
            return true;
        }
    }
    return false;
}

// 模块的 .text 段里找唯一特征码，返回命中地址；失败返回 0。
std::uintptr_t FindSig(std::uintptr_t base)
{
    auto module = DKUtil::Hook::Module{ base };
    const auto [text, textSize] = module.section(DKUtil::Hook::Module::Section::textx);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text);
    if (!bytes || textSize < sizeof(kSig)) return 0;

    std::uintptr_t first = 0;
    std::size_t count = 0;
    const std::size_t last = textSize - sizeof(kSig);
    for (std::size_t i = 0; i <= last; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < sizeof(kSig); ++j) {
            if (kSig[j] && bytes[i + j] != kSig[j]) {
                match = false;
                break;
            }
        }
        if (!match) continue;
        ++count;
        if (count == 1) first = reinterpret_cast<std::uintptr_t>(bytes + i);
        if (count > 1) return 0;
    }
    return count == 1 ? first : 0;
}

// 特征码槽地址只解析一次并缓存：热路径（每次战斗 detour）只按缓存地址读 vector。
struct Slots {
    std::uintptr_t userServices = 0;
    std::uintptr_t applied = 0;
};

Slots ResolveSlots(std::uintptr_t base)
{
    static Slots cached{};
    static std::uintptr_t cachedBase = 0;
    if (cachedBase == base && cached.applied) return cached;

    Slots out;
    const std::uintptr_t site = FindSig(base);
    if (site) {
        std::int32_t usDisp = 0;
        std::int32_t auDisp = 0;
        if (ReadBytes(site + kUserServicesDisp, &usDisp, sizeof(usDisp)) &&
            ReadBytes(site + kAppliedDisp, &auDisp, sizeof(auDisp))) {
            out.userServices = site + kUserServicesDispEnd + usDisp;
            out.applied = site + kAppliedDispEnd + auDisp;
        }
    }
    if (!out.applied) WARN("ModOrder: signature not found/ambiguous; no mod order");
    if (out.applied) {
        cached = out;
        cachedBase = base;
    }
    return out;
}

Vec ReadAppliedVec(std::uintptr_t appliedSlot, std::size_t& count)
{
    Vec vec{};
    count = 0;
    // 键名校验，防止布局变了还硬读。
    std::string key;
    if (!ReadFixedString(appliedSlot - kUgcListKeyOffset, kUgcListKeyCap, key) ||
        key != "applied_ugcs_1_0") {
        static std::atomic<int> warned{ 0 };
        if (warned.fetch_add(1) == 0) WARN("ModOrder: applied list key mismatch ('{}'); no mod order", key);
        return vec;
    }
    if (!ReadVec(appliedSlot, kUgcIdSize, vec, count)) {
        static std::atomic<int> warned{ 0 };
        if (warned.fetch_add(1) == 0) WARN("ModOrder: invalid applied vector; no mod order");
        count = 0;
        return {};
    }
    return vec;
}

std::uint64_t MakeSignature(const Vec& vec, std::size_t count)
{
    return static_cast<std::uint64_t>(count) ^
        (static_cast<std::uint64_t>(vec.first) << 8) ^
        (static_cast<std::uint64_t>(vec.last) << 24);
}

}  // namespace

std::uint64_t Signature(std::uintptr_t base)
{
    const auto slots = ResolveSlots(base);
    if (!slots.applied) return 0;
    std::size_t count = 0;
    const Vec vec = ReadAppliedVec(slots.applied, count);
    if (count == 0) return 0;  // 存档外：签名 0 表示"没有列表"
    return MakeSignature(vec, count);
}

Result Read(std::uintptr_t base)
{
    Result result;
    const auto slots = ResolveSlots(base);
    if (!slots.applied) return result;

    std::size_t appliedCount = 0;
    const Vec appliedVec = ReadAppliedVec(slots.applied, appliedCount);
    // 存档外列表为空：这是正常状态，不是失败。
    result.ok = true;
    result.signature = MakeSignature(appliedVec, appliedCount);
    if (appliedCount == 0) return result;

    std::uintptr_t services = 0;
    if (!ReadBytes(slots.userServices, &services, sizeof(services)) || !services) {
        WARN("ModOrder: UserServicesInterface empty; no mod order");
        result.ok = false;
        return result;
    }
    Vec installedVec{};
    std::size_t installedCount = 0;
    if (!ReadVec(services + kUserServicesInstalled, sizeof(void*), installedVec, installedCount)) {
        WARN("ModOrder: invalid installed vector; no mod order");
        result.ok = false;
        return result;
    }

    struct Installed {
        std::string name;
        std::string source;
        std::string path;
    };
    std::vector<Installed> installed;
    installed.reserve(installedCount);
    for (std::size_t i = 0; i < installedCount; ++i) {
        std::uintptr_t ugc = 0;
        Installed item;
        if (!ReadBytes(installedVec.first + i * sizeof(void*), &ugc, sizeof(ugc)) || !ugc ||
            !ReadFixedString(ugc + kUgcObjectId, kUgcIdNameCap, item.name) ||
            !ReadFixedString(ugc + kUgcObjectId + kUgcIdSource, kUgcIdSourceCap, item.source)) {
            WARN("ModOrder: installed item {} unreadable; no mod order", i);
            result.ok = false;
            return result;
        }
        ReadFixedString(ugc + kUgcPath, kUgcPathCap, item.path);
        installed.push_back(std::move(item));
    }

    // 游戏根目录：Darkest.exe 上溯三级。
    std::wstring exe(MAX_PATH, L'\0');
    const DWORD exeLen = ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (exeLen == 0 || exeLen >= exe.size()) {
        result.ok = false;
        return result;
    }
    exe.resize(exeLen);
    const std::wstring gameRoot = std::filesystem::path{ exe }
        .parent_path().parent_path().parent_path().wstring();

    // 按启用表顺序输出目录；name+source 都相等才算找到（与游戏 38F0B0 一致）。
    for (std::size_t i = 0; i < appliedCount; ++i) {
        const std::uintptr_t entry = appliedVec.first + i * kUgcIdSize;
        std::string name;
        std::string source;
        if (!ReadFixedString(entry, kUgcIdNameCap, name) ||
            !ReadFixedString(entry + kUgcIdSource, kUgcIdSourceCap, source)) {
            WARN("ModOrder: applied item {} unreadable; no mod order", i);
            result.ok = false;
            return result;
        }
        for (const auto& item : installed) {
            if (item.name != name || item.source != source) continue;
            std::wstring dir;
            if (ResolveDirectory(item.path, gameRoot, dir)) result.dirs.push_back(std::move(dir));
            break;
        }
    }
    INFO("ModOrder: {} enabled mods ({} dirs resolved), signature={:016X}",
        appliedCount, result.dirs.size(), result.signature);
    return result;
}

}  // namespace HeroAura::ModOrder
