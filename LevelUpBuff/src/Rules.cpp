#include "Rules.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <filesystem>
#include <iterator>
#include <unordered_set>

namespace LevelUpBuff {
namespace {

std::string_view TrimView(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

bool EqualsNoCase(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool StartsWithNoCase(std::string_view s, std::string_view prefix)
{
    return s.size() >= prefix.size() && EqualsNoCase(s.substr(0, prefix.size()), prefix);
}

// 按空白/逗号切 token，但把双引号包起来的内容作为一个 token（去掉引号）。
std::vector<std::string> SplitTokens(std::string_view s)
{
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == ',' || s[i] == '\r' || s[i] == '\n')) {
            ++i;
        }
        if (i >= s.size()) break;
        if (s[i] == '"') {
            const std::size_t begin = ++i;
            while (i < s.size() && s[i] != '"') ++i;
            out.emplace_back(s.substr(begin, i - begin));
            if (i < s.size()) ++i;
        } else {
            const std::size_t begin = i;
            while (i < s.size() && s[i] != ' ' && s[i] != '\t' && s[i] != ',' && s[i] != '\r' && s[i] != '\n') {
                ++i;
            }
            out.emplace_back(s.substr(begin, i - begin));
        }
    }
    return out;
}

template <typename T>
bool ParseNumber(std::string_view s, T& out)
{
    if (s.empty()) return false;
    T value{};
    const char* begin = s.data();
    const char* end = begin + s.size();
    const auto result = std::from_chars(begin, end, value, 10);
    if (result.ec != std::errc{} || result.ptr != end) return false;
    out = value;
    return true;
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
    for (const auto& part : p) {
        if (EqualsNoCase(part.string(), "heroes")) return true;
    }
    return false;
}

}  // namespace

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::uint32_t HashId(std::string_view id)
{
    std::uint32_t h = 0;
    for (const unsigned char c : id) {
        h = h * 53u + static_cast<std::uint32_t>(c);
    }
    return h;
}

// 与游戏 Buff::Source 表顺序一致；effect 的 .buff_source_type 用的就是这些名字。
constexpr std::string_view kSourceNames[] = {
    "bsrc_notspecified", "bsrc_skill", "bsrc_instantSkill", "bsrc_affliction",
    "bsrc_virtue", "bsrc_quirk", "bsrc_trinket", "bsrc_trinket_set",
    "bsrc_campingskill", "bsrc_deathsdoor", "bsrc_town", "bsrc_curio",
    "bsrc_stun", "bsrc_guard", "bsrc_riposte", "bsrc_item",
    "bsrc_disease", "bsrc_companion", "bsrc_deathsdoor_recovery",
    "bsrc_deathsdoor_recovery_heart_attack", "bsrc_quest_failure",
    "bsrc_completed_darkest_dungeon_quest_party_hero", "bsrc_town_event",
    "bsrc_vampire", "bsrc_never_again", "bsrc_battle_modifier", "bsrc_district",
    "bsrc_torchsettings", "bsrc_flashback_start", "bsrc_flashback_result",
    "bsrc_crit", "bsrc_trinket_additional_effect", "bsrc_quest_modifier",
    "bsrc_last_hero",
};

bool ParseBuffSource(std::string_view token, int& out)
{
    const std::string_view s = TrimView(token);
    int numeric = 0;
    if (ParseNumber(s, numeric)) {
        if (numeric < kMinSource || numeric > kMaxSource) return false;
        out = numeric;
        return true;
    }
    std::string_view name = s;
    constexpr std::string_view prefix = "bsrc_";
    if (StartsWithNoCase(name, prefix)) name.remove_prefix(prefix.size());
    for (int i = 0; i < static_cast<int>(std::size(kSourceNames)); ++i) {
        std::string_view candidate = kSourceNames[i];
        candidate.remove_prefix(prefix.size());
        if (EqualsNoCase(name, candidate)) {
            out = i;
            return true;
        }
    }
    return false;
}

std::string_view BuffSourceName(int value)
{
    if (value < 0 || value >= static_cast<int>(std::size(kSourceNames))) return "unknown";
    return kSourceNames[value];
}

bool ParseBool(std::string_view s, bool& out)
{
    if (EqualsNoCase(s, "true") || s == "1") {
        out = true;
        return true;
    }
    if (EqualsNoCase(s, "false") || s == "0") {
        out = false;
        return true;
    }
    return false;
}

InfoLineResult ParseInfoLine(std::string_view line)
{
    InfoLineResult result;
    const std::string_view text = TrimView(line);
    constexpr std::string_view kKey = "level_up_buff:";
    if (!StartsWithNoCase(text, kKey)) return result;
    result.matched = true;

    const auto tokens = SplitTokens(text.substr(kKey.size()));

    // 一个 .id 后面可以跟多个 buff id，它们共用同一组选项。
    struct Group {
        std::vector<std::string> ids;
        std::vector<int> levels;
        int source = kDefaultSource;
        int sourcedata = 0;
        bool stack = false;
    };
    Group group;
    bool bad = false;

    auto needValue = [&](std::size_t& i, std::string_view what) -> bool {
        if (i + 1 >= tokens.size()) {
            WARN("level_up_buff: {} needs a value, ignoring line", what);
            bad = true;
            return false;
        }
        ++i;
        return true;
    };

    // 收束当前组：为每个 id 生成一条独立规则；重复 id 会各占一条。
    auto finish = [&]() {
        if (bad || group.ids.empty()) return;
        for (const auto& id : group.ids) {
            if (id.empty()) continue;
            BuffRule rule;
            rule.id = id;
            rule.hash = HashId(id);
            rule.levels = group.levels;
            rule.source = group.source;
            rule.sourcedata = group.sourcedata;
            rule.stack = group.stack;
            result.rules.push_back(std::move(rule));
        }
        group = Group{};
    };

    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::string& token = tokens[i];
        if (EqualsNoCase(token, ".id")) {
            finish();
            if (!needValue(i, ".id")) break;
            // 一直吃到下一个点号开头的参数为止：.id "a" "b" "c" .level 2
            while (i < tokens.size() && !tokens[i].empty() && tokens[i].front() != '.') {
                group.ids.push_back(tokens[i]);
                ++i;
            }
            if (group.ids.empty()) {
                WARN("level_up_buff: .id needs at least one value, ignoring line");
                bad = true;
                break;
            }
            --i;
        } else if (EqualsNoCase(token, ".level")) {
            if (!needValue(i, ".level")) break;
            int level = 0;
            if (!ParseNumber(tokens[i], level) || level < kMinLevel || level > kMaxLevel) {
                WARN("level_up_buff: .level out of range [{}, {}], ignoring line", kMinLevel, kMaxLevel);
                bad = true;
                break;
            }
            if (std::find(group.levels.begin(), group.levels.end(), level) == group.levels.end()) {
                group.levels.push_back(level);
            }
        } else if (EqualsNoCase(token, ".source")) {
            if (!needValue(i, ".source")) break;
            int source = 0;
            if (!ParseBuffSource(tokens[i], source)) {
                WARN("level_up_buff: .source '{}' is not a Buff::Source name/index, ignoring line", tokens[i]);
                bad = true;
                break;
            }
            group.source = source;
        } else if (EqualsNoCase(token, ".sourcedata")) {
            if (!needValue(i, ".sourcedata")) break;
            int data = 0;
            if (!ParseNumber(tokens[i], data)) {
                WARN("level_up_buff: .sourcedata needs an integer, ignoring line");
                bad = true;
                break;
            }
            group.sourcedata = data;
        } else if (EqualsNoCase(token, ".stack")) {
            if (!needValue(i, ".stack")) break;
            bool value = false;
            if (!ParseBool(tokens[i], value)) {
                WARN("level_up_buff: .stack needs true/false, ignoring line");
                bad = true;
                break;
            }
            group.stack = value;
        } else if (!token.empty() && token.front() == '.') {
            WARN("level_up_buff: unknown token '{}', ignoring line", token);
            bad = true;
            break;
        } else if (group.ids.empty()) {
            // 裸 id 写法只收一个 id；多个 id 请用 .id "a" "b"
            group.ids.push_back(token);
        } else {
            WARN("level_up_buff: unexpected token '{}', ignoring line", token);
            bad = true;
            break;
        }
    }

    if (bad) {
        result.rules.clear();
        return result;
    }
    finish();
    result.valid = !result.rules.empty();
    return result;
}

void ParseInfoFile(const std::wstring& path, const std::string& classId, BuffRuleMap& rules)
{
    std::string text;
    if (!ReadTextFile(path, text)) return;

    const std::string id = Lower(classId);
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view line(text.data() + pos,
            nl == std::string::npos ? text.size() - pos : nl - pos);
        pos = (nl == std::string::npos) ? text.size() + 1 : nl + 1;

        const auto parsed = ParseInfoLine(line);
        if (!parsed.matched || !parsed.valid) continue;

        auto& list = rules[id];
        for (const auto& parsedRule : parsed.rules) {
            // 同一文件内相同 id 每出现一次就追加一条，升级时真的叠多份。
            list.push_back(parsedRule);
            INFO("level_up_buff from info: class={} id={} hash={:08X} levels={} source={}",
                id, parsedRule.id, parsedRule.hash, parsedRule.levels.size(),
                BuffSourceName(parsedRule.source));
        }
    }
}

void ScanHeroesRoot(const std::wstring& root, BuffRuleMap& rules)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return;

    // 先收齐这个根目录的规则：同一个根里重复 id 保留多份。
    BuffRuleMap local;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec)) {
        if (ec) break;
        const auto& path = it->path();
        if (!it->is_regular_file(ec)) continue;
        const std::string name = path.filename().string();
        if (name.size() < 13 || name.compare(name.size() - 13, 13, ".info.darkest") != 0) continue;
        if (!HasHeroesComponent(path)) continue;

        std::string classId = path.parent_path().filename().string();
        if (classId.empty()) classId = path.stem().string();
        ParseInfoFile(path.wstring(), classId, local);
    }

    // 跨根目录：高优先级根里出现过的 id 覆盖掉低优先级根的同 id 规则，
    // 但高优先级根内部的重复规则全部保留。
    for (auto& [cls, incoming] : local) {
        auto& dst = rules[cls];
        std::unordered_set<std::uint32_t> hashes;
        hashes.reserve(incoming.size());
        for (const auto& rule : incoming) hashes.insert(rule.hash);
        dst.erase(std::remove_if(dst.begin(), dst.end(), [&](const BuffRule& rule) {
            return hashes.count(rule.hash) != 0;
        }), dst.end());
        dst.insert(dst.end(), std::make_move_iterator(incoming.begin()),
            std::make_move_iterator(incoming.end()));
    }
}

void LoadRules(const std::wstring& gameRoot, BuffRuleMap& rules)
{
    const std::filesystem::path root(gameRoot);

    // 优先级低 -> 高：游戏本体、创意工坊、本地 MOD。
    ScanHeroesRoot((root / "heroes").wstring(), rules);

    std::filesystem::path workshop;
    if (root.has_parent_path() && root.parent_path().has_parent_path()) {
        workshop = root.parent_path().parent_path() / "workshop" / "content" / "262060";
    }
    if (!workshop.empty()) ScanHeroesRoot(workshop.wstring(), rules);

    ScanHeroesRoot((root / "mods").wstring(), rules);
}

bool ReadInlineId(const void* p, char out[64])
{
    out[0] = 0;
    if (!p) return false;
    __try {
        const char* c = static_cast<const char*>(p);
        for (int i = 0; i < 63; ++i) {
            const char ch = c[i];
            if (ch == 0) {
                out[i] = 0;
                return i > 0;
            }
            const unsigned char u = static_cast<unsigned char>(ch);
            if (!std::isalnum(u) && ch != '_' && ch != '-' && ch != '.') return false;
            out[i] = ch;
        }
        out[63] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = 0;
        return false;
    }
}

}  // namespace LevelUpBuff
