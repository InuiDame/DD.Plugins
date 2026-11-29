// 离线单测：只测纯逻辑（info 行解析、哈希、覆盖），不加载 DLL、不碰真实 exe。
#include "Rules.h"

#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void Check(bool ok, const char* name)
{
    if (!ok) {
        ++g_failures;
        std::printf("[FAIL] %s\n", name);
    } else {
        std::printf("[ OK ] %s\n", name);
    }
}

void WriteFile(const fs::path& p, const std::string& text)
{
    fs::create_directories(p.parent_path());
    FILE* f = nullptr;
    _wfopen_s(&f, p.wstring().c_str(), L"wb");
    if (!f) return;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

void TestHash()
{
    // h = h*53 + c；与 dd_immune 的 Hash("stunned")==0xF9DA5CF5 同算法。
    using LevelUpBuff::HashId;
    Check(HashId("stunned") == 0xF9DA5CF5u, "hash matches game algorithm");
    Check(HashId("") == 0u, "hash of empty string");
    Check(HashId("a") == 97u, "hash of single byte");
}

void TestParseInfoLine()
{
    using LevelUpBuff::ParseInfoLine;

    auto a = ParseInfoLine("  level_up_buff: .id \"crusader_buff\" .level 2 .level 4 .source bsrc_town_event .sourcedata 7 .stack false  ");
    Check(a.matched && a.valid && a.rules.size() == 1, "full form matched");
    const auto& ar = a.rules[0];
    Check(ar.id == "crusader_buff", "full form id");
    Check(ar.levels.size() == 2 && ar.levels[0] == 2 && ar.levels[1] == 4, "full form levels");
    Check(ar.source == 22 && ar.sourcedata == 7, "bsrc name -> source index");
    Check(!ar.stack, "explicit stack false");
    Check(ar.hash == LevelUpBuff::HashId("crusader_buff"), "full form hash");

    auto b = ParseInfoLine("LEVEL_UP_BUFF: my_buff");
    Check(b.matched && b.valid && b.rules.size() == 1 && b.rules[0].id == "my_buff", "case-insensitive key + bare id");
    Check(b.rules[0].levels.empty() && b.rules[0].source == 22, "defaults");

    auto c = ParseInfoLine("level_up_buff: .id \"stack_buff\" .level 6 .stack TRUE .source bsrc_never_again");
    Check(c.valid && c.rules[0].stack && c.rules[0].source == 24, "explicit stack true + bsrc name");

    auto numeric = ParseInfoLine("level_up_buff: .id \"old\" .source 10");
    Check(numeric.valid && numeric.rules[0].source == 10, "numeric source still accepted");

    auto noPrefix = ParseInfoLine("level_up_buff: .id \"np\" .source town_event");
    Check(noPrefix.valid && noPrefix.rules[0].source == 22, "bsrc_ prefix optional");

    auto mixed = ParseInfoLine("level_up_buff: .id \"mixed\" .source Bsrc_District");
    Check(mixed.valid && mixed.rules[0].source == 26, "bsrc name case-insensitive");

    auto d = ParseInfoLine("level_up_buff: .id \"bad\" .level 99");
    Check(d.matched && !d.valid && d.rules.empty(), "level out of range rejected");

    auto e = ParseInfoLine("level_up_buff: .id \"bad\" .source 34");
    Check(e.matched && !e.valid, "source out of range rejected");

    auto e2 = ParseInfoLine("level_up_buff: .id \"bad\" .source bsrc_not_a_real_source");
    Check(e2.matched && !e2.valid, "unknown bsrc name rejected");

    auto f = ParseInfoLine("level_up_buff: .id");
    Check(f.matched && !f.valid, "missing id value rejected");

    auto g = ParseInfoLine("level_up_buff: .id \"x\" .bogus 1");
    Check(g.matched && !g.valid, "unknown token rejected");

    auto h = ParseInfoLine("resistances: .stun 40%");
    Check(!h.matched && !h.valid, "unrelated line ignored");

    auto i = ParseInfoLine("level_up_buff: .id \"dup\" .level 3 .level 3");
    Check(i.valid && i.rules.size() == 1 && i.rules[0].levels.size() == 1, "duplicate level deduped");

    auto j = ParseInfoLine("level_up_buff: .id \"has space\"");
    Check(j.valid && j.rules[0].id == "has space", "quoted id with space");

    auto s1 = ParseInfoLine("level_up_buff: .id \"x\" .stack");
    Check(s1.matched && !s1.valid, "stack without true/false rejected");

    auto s2 = ParseInfoLine("level_up_buff: .id \"x\" .stack maybe");
    Check(s2.matched && !s2.valid, "invalid stack value rejected");

    auto multi = ParseInfoLine("level_up_buff: .id \"low\" .level 2 .id \"high\" .level 4 .source bsrc_town");
    Check(multi.valid && multi.rules.size() == 2, "one line -> two buff rules");
    if (multi.rules.size() == 2) {
        Check(multi.rules[0].id == "low" && multi.rules[0].levels.size() == 1 && multi.rules[0].levels[0] == 2,
            "first rule keeps its level");
        Check(multi.rules[1].id == "high" && multi.rules[1].levels.size() == 1 && multi.rules[1].levels[0] == 4
            && multi.rules[1].source == 10, "second rule gets its own level/source");
    }

    auto ids = ParseInfoLine("level_up_buff: .id \"a\" \"b\" \"c\" .level 2 .source bsrc_town");
    Check(ids.valid && ids.rules.size() == 3, "one .id with three buff ids");
    if (ids.rules.size() == 3) {
        bool ok = true;
        for (const auto& r : ids.rules) {
            if (!(r.levels.size() == 1 && r.levels[0] == 2 && r.source == 10)) ok = false;
        }
        Check(ids.rules[0].id == "a" && ids.rules[1].id == "b" && ids.rules[2].id == "c" && ok,
            "all ids share the same options");
    }

    auto repeatedIds = ParseInfoLine("level_up_buff: .id \"x\" \"x\" .level 2");
    Check(repeatedIds.valid && repeatedIds.rules.size() == 2
        && repeatedIds.rules[0].id == "x" && repeatedIds.rules[1].id == "x",
        "same id twice in one .id -> two rules");

    auto repeatedDots = ParseInfoLine("level_up_buff: .id \"y\" .level 2 .id \"y\" .level 2");
    Check(repeatedDots.valid && repeatedDots.rules.size() == 2
        && repeatedDots.rules[0].id == "y" && repeatedDots.rules[1].id == "y",
        "repeated .id with same id -> two rules");
}

void TestSourceNames()
{
    using LevelUpBuff::BuffSourceName;
    using LevelUpBuff::ParseBuffSource;

    int value = -1;
    Check(ParseBuffSource("bsrc_town_event", value) && value == 22, "parse bsrc_town_event");
    Check(BuffSourceName(22) == "bsrc_town_event", "source 22 name");
    Check(ParseBuffSource("bsrc_last_hero", value) && value == 33, "last source index");
    Check(!ParseBuffSource("bsrc_format", value), "format sentinel is not a source");
    Check(BuffSourceName(99) == "unknown", "unknown source name fallback");
}

void TestDifferentLevelsDifferentBuffs()
{
    using LevelUpBuff::BuffRuleMap;
    using LevelUpBuff::ParseInfoFile;

    const fs::path tmp = fs::temp_directory_path() / "lub_test_levels";
    fs::remove_all(tmp);
    const fs::path file = tmp / "heroes" / "highwayman" / "highwayman.info.darkest";
    WriteFile(file,
        "level_up_buff: .id \"buff_lv2\" .level 2\n"
        "level_up_buff: .id \"buff_lv4\" .level 4 .stack true\n"
        "level_up_buff: .id \"every lv\" .source bsrc_town_event\n");

    BuffRuleMap rules;
    ParseInfoFile(file.wstring(), "highwayman", rules);
    const auto it = rules.find("highwayman");
    Check(it != rules.end() && it->second.size() == 3, "three independent rules");
    if (it != rules.end() && it->second.size() == 3) {
        bool lv2 = false, lv4 = false, always = false;
        for (const auto& r : it->second) {
            if (r.id == "buff_lv2") lv2 = r.levels.size() == 1 && r.levels[0] == 2 && !r.stack;
            if (r.id == "buff_lv4") lv4 = r.levels.size() == 1 && r.levels[0] == 4 && r.stack;
            if (r.id == "every lv") always = r.levels.empty() && r.source == 22;
        }
        Check(lv2, "level 2 uses buff_lv2");
        Check(lv4, "level 4 uses buff_lv4");
        Check(always, "no .level means every level");
    }
    fs::remove_all(tmp);
}

void TestManyBuffsAtOneLevel()
{
    using LevelUpBuff::BuffRuleMap;
    using LevelUpBuff::ParseInfoFile;

    const fs::path tmp = fs::temp_directory_path() / "lub_test_same_level";
    fs::remove_all(tmp);
    const fs::path file = tmp / "heroes" / "crusader" / "crusader.info.darkest";
    WriteFile(file,
        "level_up_buff: .id \"lv2_a\" .level 2\n"
        "level_up_buff: .id \"lv2_b\" .level 2 .source bsrc_town\n"
        "level_up_buff: .id \"lv2_c\" .level 2 .stack true\n");

    BuffRuleMap rules;
    ParseInfoFile(file.wstring(), "crusader", rules);
    const auto it = rules.find("crusader");
    Check(it != rules.end() && it->second.size() == 3, "three buffs at the same level");
    if (it != rules.end()) {
        int atLv2 = 0;
        bool allLv2 = true;
        for (const auto& r : it->second) {
            if (r.levels.size() == 1 && r.levels[0] == 2) ++atLv2;
            else allLv2 = false;
        }
        Check(atLv2 == 3 && allLv2, "every rule keeps level 2");
    }
    fs::remove_all(tmp);
}

void TestParseInfoFileDuplicates()
{
    using LevelUpBuff::BuffRuleMap;
    using LevelUpBuff::ParseInfoFile;

    const fs::path tmp = fs::temp_directory_path() / "lub_test_parse_info";
    fs::remove_all(tmp);
    const fs::path file = tmp / "heroes" / "crusader" / "crusader.info.darkest";
    WriteFile(file,
        "level_up_buff: .id \"first\" .level 2\n"
        "resistances: .stun 40%\n"
        "level_up_buff: .id \"second\" .source 26\n"
        "level_up_buff: .id \"first\" .level 5 .source 10\n");

    BuffRuleMap rules;
    ParseInfoFile(file.wstring(), "Crusader", rules);
    const auto it = rules.find("crusader");
    Check(it != rules.end(), "class id lowercased");
    if (it == rules.end()) return;
    Check(it->second.size() == 3, "same id appends, not overrides");
    int firstCount = 0;
    bool second = false, firstAt2 = false, firstAt5 = false;
    for (const auto& r : it->second) {
        if (r.id == "first") {
            ++firstCount;
            if (r.levels.size() == 1 && r.levels[0] == 2) firstAt2 = true;
            if (r.levels.size() == 1 && r.levels[0] == 5 && r.source == 10) firstAt5 = true;
        }
        if (r.id == "second") second = r.levels.empty() && r.source == 26;
    }
    Check(firstCount == 2 && firstAt2 && firstAt5, "both copies of first kept");
    Check(second, "second rule kept");
    fs::remove_all(tmp);
}

void TestScanRootsPriority()
{
    using LevelUpBuff::BuffRuleMap;
    using LevelUpBuff::ScanHeroesRoot;
    using LevelUpBuff::HashId;

    const fs::path tmp = fs::temp_directory_path() / "lub_test_scan_roots";
    fs::remove_all(tmp);
    const fs::path game = tmp / "game";
    const fs::path mod = tmp / "mods";
    WriteFile(game / "heroes" / "highwayman" / "highwayman.info.darkest",
        "level_up_buff: .id \"from_game\" .level 2\n");
    WriteFile(mod / "heroes" / "highwayman" / "highwayman.info.darkest",
        "level_up_buff: .id \"from_mod\" .level 4\n"
        "level_up_buff: .id \"from_game\" .level 6\n");

    BuffRuleMap rules;
    ScanHeroesRoot(game.wstring(), rules);
    Check(rules["highwayman"].size() == 1 && rules["highwayman"][0].id == "from_game", "root scan reads game file");
    ScanHeroesRoot(mod.wstring(), rules);
    Check(rules["highwayman"].size() == 2, "higher root adds new id");

    bool fromGame = false, fromMod = false;
    for (const auto& r : rules["highwayman"]) {
        if (r.id == "from_game") {
            fromGame = true;
            Check(r.hash == HashId("from_game") && r.levels.size() == 1 && r.levels[0] == 6,
                "higher root overrides same id");
        }
        if (r.id == "from_mod") { fromMod = true; }
    }
    Check(fromGame && fromMod, "both roots represented");
    fs::remove_all(tmp);
}

}  // namespace

int main()
{
    TestHash();
    TestParseInfoLine();
    TestSourceNames();
    TestDifferentLevelsDifferentBuffs();
    TestManyBuffsAtOneLevel();
    TestParseInfoFileDuplicates();
    TestScanRootsPriority();
    std::printf("%s: %d failure(s)\n", g_failures == 0 ? "ALL PASS" : "FAILED", g_failures);
    return g_failures ? 1 : 0;
}
