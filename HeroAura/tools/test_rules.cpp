#include "Rules.h"
#include "Utf8Path.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool ok, const char* name)
{
    if (!ok) {
        std::cerr << "FAIL: " << name << '\n';
        ++g_failures;
    } else {
        std::cout << "ok: " << name << '\n';
    }
}

std::uint32_t ReferenceHash(std::string_view s)
{
    std::uint32_t h = 0;
    for (char c : s) h = h * 53u + static_cast<unsigned char>(c);
    return h;
}

// 与 src/Hooks.cpp 的常量保持一致；改那边时这里要同步。
std::size_t CountPattern(const std::vector<unsigned char>& file,
    const std::vector<int>& pat)
{
    if (pat.empty() || pat.size() > file.size()) return 0;
    std::size_t count = 0;
    for (std::size_t i = 0; i + pat.size() <= file.size(); ++i) {
        bool ok = true;
        for (std::size_t j = 0; j < pat.size(); ++j) {
            if (pat[j] >= 0 && file[i + j] != static_cast<unsigned char>(pat[j])) {
                ok = false;
                break;
            }
        }
        if (ok) ++count;
    }
    return count;
}

}  // namespace

int main(int argc, char** argv)
{
    using namespace HeroAura;

    Check(HashId("bearer_buff_dmgL") == ReferenceHash("bearer_buff_dmgL"), "hash matches game algorithm");
    Check(HashId("disable_heal") != HashId("disable_guard"), "distinct ids hash differently");

    {
        const auto r = ParseInfoLine("battle_modifier: .accelerate_stall_penalty False .living_other_enemy_buffs bearer_buff_dmgL bearer_buff_dmgH");
        Check(r.matched && r.hasFriendly && !r.hasHostile, "monster-style friendly line detected");
        Check(r.friendly.size() == 2 && r.friendly[0] == HashId("bearer_buff_dmgL") &&
              r.friendly[1] == HashId("bearer_buff_dmgH"), "friendly ids parsed in order");
    }
    {
        const auto r = ParseInfoLine("battle_modifier: .can_surprise True .living_hero_buff_instance_ids disable_heal");
        Check(r.hasHostile && !r.hasFriendly, "hostile line detected");
        Check(r.hostile.size() == 1 && r.hostile[0] == HashId("disable_heal"), "hostile id parsed");
    }
    {
        const auto r = ParseInfoLine(".LIVING_OTHER_ENEMY_BUFFS \"an_barrel_effect_dmgl\" \"an_barrel_effect_dmgh\" .living_hero_buff_instance_ids disable_guard");
        Check(r.friendly.size() == 2, "quoted ids parsed");
        Check(r.friendly[0] == HashId("an_barrel_effect_dmgl"), "quotes stripped before hashing");
        Check(r.hostile.size() == 1 && r.hostile[0] == HashId("disable_guard"),
            "second key on same line parsed after '.' boundary");
    }
    {
        const auto r = ParseInfoLine(".living_other_enemy_buffs a b c d e f g h i j");
        Check(r.friendly.size() == 8, "at most 8 ids like the game parser");
    }
    {
        const auto r = ParseInfoLine(".living_other_enemy_buffs a b .disable_stall_penalty True");
        Check(r.friendly.size() == 2, "stops at next '.param'");
    }
    {
        const auto r = ParseInfoLine("combat_skill: .id \"strike\" .effect \"a\"");
        Check(!r.matched, "unrelated line ignored");
    }
    {
        const auto r = ParseInfoLine("  // battle_modifier: .living_other_enemy_buffs foo");
        Check(!r.matched, "comment line ignored");
    }
    {
        AuraSet set;
        ParseInfoText("stats: .hp 30\n"
                      "battle_modifier: .living_other_enemy_buffs ally_a\n"
                      "battle_modifier: .living_hero_buff_instance_ids foe_a foe_b\n"
                      "combat_skill: .id x\n", set);
        Check(set.friendly.size() == 1 && set.hostile.size() == 2, "multi-line text merged");
    }
    Check(Lower("Crusader") == "crusader", "class id lowercased");

    // 硬验证 UTF-8 输出：旧 path.string() 在中文 ACP(936) 下给的是 GBK 字节，
    // 与下面预期的 UTF-8 序列不同；这条断言在任何代码页下都能抓到 ACP 窄化。
    {
        const std::string expected = "C:\\\xE6\xB8\xB8\xE6\x88\x8F\\heroes";  // C:\游戏\heroes
        Check(DdPath::Utf8(std::filesystem::path(L"C:\\\u6E38\u620F\\heroes")) == expected,
            "path narrow uses UTF-8, not system ACP");
    }

    // 回归：玩家安装路径含 ACP 无法表示的字符（中文/日文）时，
    // 原先 path.string() 会抛 filesystem_error 并中断整个扫描。
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path root = fs::temp_directory_path() / L"dd_aura_路径_アイウ";
        const fs::path classDir = root / "heroes" / L"勇士_アイウ";
        fs::create_directories(classDir, ec);
        Check(!ec, "create non-ASCII test path");
        const fs::path info = classDir / L"勇士_アイウ.info.darkest";
        {
            std::ofstream out(info, std::ios::binary | std::ios::trunc);
            out << "battle_modifier: .living_other_enemy_buffs ally_x\n";
        }

        AuraMap rules;
        bool threw = false;
        std::string err;
        try {
            LoadRules(root.wstring(), rules);
        } catch (const std::exception& e) {
            threw = true;
            err = e.what();
        }
        const std::string survived = std::string("LoadRules survives non-ASCII path") +
            (threw ? std::string(": ") + err : std::string());
        Check(!threw, survived.c_str());
        const std::string expectedId = DdPath::ToUtf8(L"勇士_アイウ");
        const auto it = rules.find(expectedId);
        Check(it != rules.end() && !it->second.friendly.empty(),
            "non-ASCII class aura parsed");
        fs::remove_all(root, ec);
    }

    // 回归：游戏语义是「下面的覆盖上面的」= 后加载的 mod 同名文件整份覆盖。
    // 按 mod 加载顺序传入时，后一个 mod 的定义必须生效；顺序反过来结果也要反过来。
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path root = fs::temp_directory_path() / L"dd_aura_order_test";
        // 两个 mod 各自 heroes/crusader/crusader.info.darkest，光环参数不同。
        const fs::path d1 = root / "mods" / "aaa_first" / "heroes" / "crusader";
        const fs::path d2 = root / "mods" / "zzz_second" / "heroes" / "crusader";
        fs::create_directories(d1, ec);
        fs::create_directories(d2, ec);
        {
            std::ofstream out(d1 / "crusader.info.darkest", std::ios::binary | std::ios::trunc);
            out << "battle_modifier: .living_other_enemy_buffs ally_first\n";
        }
        {
            std::ofstream out(d2 / "crusader.info.darkest", std::ios::binary | std::ios::trunc);
            out << "battle_modifier: .living_other_enemy_buffs ally_second\n";
        }

        const std::vector<std::wstring> order = { d1.wstring(), d2.wstring() };
        AuraMap rules;
        LoadRulesOrdered(root.wstring(), order, rules);
        const auto it = rules.find("crusader");
        Check(it != rules.end() && it->second.friendly.size() == 1 &&
              it->second.friendly[0] == HashId("ally_second"),
            "later mod in load order overrides earlier");

        // 反序：先 zzz 后 aaa，结果应变成 aaa 的。
        const std::vector<std::wstring> reverse = { d2.wstring(), d1.wstring() };
        AuraMap rules2;
        LoadRulesOrdered(root.wstring(), reverse, rules2);
        const auto it2 = rules2.find("crusader");
        Check(it2 != rules2.end() && it2->second.friendly.size() == 1 &&
              it2->second.friendly[0] == HashId("ally_first"),
            "reversed order flips the winner");
        fs::remove_all(root, ec);
    }

    if (argc > 1) {
        std::ifstream in(argv[1], std::ios::binary);
        if (in) {
            const std::vector<unsigned char> file((std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>());
            const std::vector<int> apply{
                0x48,0x89,0x5C,0x24,0x18,0x56,0x57,0x41,0x56,0x48,0x81,0xEC,0x40,0x04,0x00,0x00,
                0x48,0x8B,0x05,-1,-1,-1,-1,0x48,0x33,0xC4,0x48,0x89,0x84,0x24,0x30,0x04,0x00,0x00,
            };
            const std::vector<int> hostile{
                0x4D,0x8D,0x85,0xB8,0x0F,0x00,0x00,0x48,0x8B,0x13,
                0x48,0x8D,0x8D,0x60,0x0D,0x00,0x00,0xE8,-1,-1,-1,-1,
            };
            const std::vector<int> friendly{
                0x4D,0x8D,0x85,0xA0,0x0F,0x00,0x00,0x49,0x8B,0x14,0xD9,
                0x48,0x8D,0x8D,0x60,0x0D,0x00,0x00,0xE8,-1,-1,-1,-1,
            };
            const std::vector<int> raid{
                0x4C,0x8B,0x3D,-1,-1,-1,-1,0x45,0x33,0xE4,0x4C,0x89,0x65,0x0F,0x48,0x8D,
            };
            const std::vector<int> trayBase{
                0x48,0x8B,0x0B,0x8B,0x89,0x40,0x01,0x00,0x00,0xE8,-1,-1,-1,-1,
                0x48,0x85,0xC0,0x74,0x0F,0x48,0x8D,0x90,
            };
            auto tray = trayBase;
            tray.insert(tray.end(), {0x30,0x11,0x00,0x00});
            auto trayDebuff = trayBase;
            trayDebuff.insert(trayDebuff.end(), {0x40,0x11,0x00,0x00});
            const std::vector<int> createImage{
                0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x48,0x83,0xEC,0x60,0x48,0x8B,0x05,
                -1,-1,-1,-1,0x48,0x33,0xC4,0x48,0x89,0x44,0x24,0x58,0x48,0x8B,0xFA,
            };
            Check(CountPattern(file, apply) == 1, "apply pattern unique in exe");
            Check(CountPattern(file, hostile) == 1, "hostile aura pattern unique in exe");
            Check(CountPattern(file, friendly) == 1, "friendly aura pattern unique in exe");
            Check(CountPattern(file, raid) == 1, "Raid::Current pattern unique in exe");
            Check(CountPattern(file, tray) == 1, "buff tray lookup pattern unique in exe");
            Check(CountPattern(file, trayDebuff) == 1, "debuff tray lookup pattern unique in exe");
            Check(CountPattern(file, createImage) == 1, "CreateImage pattern unique in exe");
        } else {
            std::cerr << "cannot open exe: " << argv[1] << '\n';
        }
    }

    std::cout << (g_failures ? "== FAIL ==\n" : "== ALL PASS ==\n");
    return g_failures ? 1 : 0;
}
