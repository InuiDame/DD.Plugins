#include "Rules.h"
#include "Utf8Path.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <filesystem>

namespace HeroAura {
namespace {

constexpr std::string_view kFriendlyKey = ".living_other_enemy_buffs";
constexpr std::string_view kHostileKey = ".living_hero_buff_instance_ids";
constexpr std::size_t kMaxIds = 8;  // 游戏的解析助手一次最多读 8 个 id

bool EqualsNoCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::size_t FindNoCase(std::string_view text, std::string_view needle)
{
    if (needle.empty() || needle.size() > text.size()) return std::string_view::npos;
    for (std::size_t i = 0; i + needle.size() <= text.size(); ++i) {
        if (EqualsNoCase(text.substr(i, needle.size()), needle)) return i;
    }
    return std::string_view::npos;
}

bool IsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',';
}

// 从 key 之后读最多 8 个 token；以 '.' 开头的 token 视为下一个参数。
void ParseIds(std::string_view rest, std::vector<std::uint32_t>& out)
{
    std::size_t i = 0;
    for (std::size_t n = 0; n < kMaxIds; ++n) {
        while (i < rest.size() && IsSpace(rest[i])) ++i;
        if (i >= rest.size() || rest[i] == '.') break;

        std::string_view token;
        if (rest[i] == '"') {
            const std::size_t begin = ++i;
            const std::size_t end = rest.find('"', begin);
            token = rest.substr(begin, end == std::string_view::npos ? rest.size() - begin : end - begin);
            i = end == std::string_view::npos ? rest.size() : end + 1;
        } else {
            const std::size_t begin = i;
            while (i < rest.size() && !IsSpace(rest[i])) ++i;
            token = rest.substr(begin, i - begin);
        }
        if (!token.empty() && token.front() != '.') out.push_back(HashId(token));
    }
}

bool ReadTextFile(const std::wstring& path, std::string& out)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len > 0) {
        out.resize(static_cast<std::size_t>(len));
        if (fread(out.data(), 1, out.size(), f) != out.size()) {
            out.clear();
            fclose(f);
            return false;
        }
    }
    fclose(f);
    return true;
}

bool HasHeroesComponent(const std::filesystem::path& p)
{
    // 宽字符比较：part.string() 遇到 ACP 无法表示的字符会抛 filesystem_error。
    for (const auto& part : p) {
        if (DdPath::EqualsNoCaseWide(part.native(), L"heroes")) return true;
    }
    return false;
}

bool EndsWithInfoDarkest(const std::wstring& name)
{
    return DdPath::EndsWithNoCaseWide(name, L".info.darkest");
}

void ScanHeroesRoot(const std::wstring& root, AuraMap& rules)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        const auto& path = it->path();
        if (!it->is_regular_file(ec)) continue;
        const std::wstring name = path.filename().wstring();
        if (!EndsWithInfoDarkest(name)) continue;
        if (!HasHeroesComponent(path)) continue;

        // 职业 id 统一按 UTF-8 存；游戏的哈希也是按 info 文件字节算的。
        std::string classId = DdPath::ToUtf8(path.parent_path().filename().wstring());
        if (classId.empty()) classId = DdPath::ToUtf8(path.stem().wstring());

        std::string text;
        if (!ReadTextFile(path.wstring(), text)) continue;
        AuraSet parsed;
        ParseInfoText(text, parsed);
        const bool hasAura = !parsed.empty();
        const std::string id = Lower(classId);
        // 空规则不覆盖已有光环。玩家装了大量 MOD 时，多数 MOD 都带一份无光环
        // 参数的英雄 info；若让它们整份覆盖，前面积累的光环会被清空，最终
        // withAura=0，插件一个 hook 都不装（实测日志：扫到 crusader 光环后
        // 又被后扫的同名文件覆盖，导致光环完全失效）。带光环的文件才覆盖，
        // 仍保持 MOD 优先级：后扫到的光环参数覆盖先扫到的。
        if (!hasAura && rules.count(id) != 0) continue;
        const std::size_t friendlyCount = parsed.friendly.size();
        const std::size_t hostileCount = parsed.hostile.size();
        rules[id] = std::move(parsed);
        if (hasAura) {
            INFO("hero aura from info: class={} friendly={} hostile={} path={}",
                id, friendlyCount, hostileCount, DdPath::Utf8(path));
        }
    }
}

}  // namespace

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::uint32_t HashId(std::string_view s)
{
    std::uint32_t h = 0;
    for (const char c : s) {
        h = h * 53u + static_cast<unsigned char>(c);
    }
    return h;
}

LineResult ParseInfoLine(std::string_view line)
{
    LineResult result;
    // 注释行不当成配置（游戏数据文件里常见 // 注释）。
    std::size_t first = 0;
    while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;
    if (first >= line.size() || line[first] == ';' || line[first] == '#' ||
        (line[first] == '/' && first + 1 < line.size() && line[first + 1] == '/')) {
        return result;
    }
    const std::size_t friendly = FindNoCase(line, kFriendlyKey);
    const std::size_t hostile = FindNoCase(line, kHostileKey);
    if (friendly == std::string_view::npos && hostile == std::string_view::npos) return result;

    result.matched = true;
    if (friendly != std::string_view::npos) {
        result.hasFriendly = true;
        ParseIds(line.substr(friendly + kFriendlyKey.size()), result.friendly);
    }
    if (hostile != std::string_view::npos) {
        result.hasHostile = true;
        // 两个键在同一行时，friendly 的 token 解析会在 '.' 处停止，互不干扰。
        ParseIds(line.substr(hostile + kHostileKey.size()), result.hostile);
    }
    return result;
}

void ParseInfoText(const std::string& text, AuraSet& set)
{
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view line(text.data() + pos,
            nl == std::string::npos ? text.size() - pos : nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;

        const LineResult parsed = ParseInfoLine(line);
        if (parsed.hasFriendly) set.friendly = parsed.friendly;
        if (parsed.hasHostile) set.hostile = parsed.hostile;
    }
}

void LoadRules(const std::wstring& gameRoot, AuraMap& rules)
{
    const std::filesystem::path root(gameRoot);

    // 优先级低 -> 高，与游戏的 mod 覆盖顺序一致。
    ScanHeroesRoot((root / "heroes").wstring(), rules);

    std::filesystem::path workshop;
    if (root.has_parent_path() && root.parent_path().has_parent_path()) {
        workshop = root.parent_path().parent_path() / "workshop" / "content" / "262060";
    }
    if (!workshop.empty()) ScanHeroesRoot(workshop.wstring(), rules);

    ScanHeroesRoot((root / "mods").wstring(), rules);
}

bool ReadClassId(const void* actor, char out[64])
{
    out[0] = 0;
    if (!actor) return false;
    __try {
        const auto* bytes = static_cast<const std::uint8_t*>(actor);
        const void* const* cls = reinterpret_cast<const void* const*>(bytes + 0x1320);
        const void* classPtr = *cls;
        if (!classPtr) return false;
        const char* s = static_cast<const char*>(classPtr) + 0x08;
        for (int i = 0; i < 63; ++i) {
            const char c = s[i];
            if (c == 0) {
                out[i] = 0;
                return i > 0;
            }
            const unsigned char u = static_cast<unsigned char>(c);
            if (!std::isalnum(u) && c != '_' && c != '-' && c != '.') return false;
            out[i] = c;
        }
        out[63] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
        return false;
    }
}

}  // namespace HeroAura
