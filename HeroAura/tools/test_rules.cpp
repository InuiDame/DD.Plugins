#include "Rules.h"

#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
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
