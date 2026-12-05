#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace HeroAura {

// 一个英雄职业的两个光环参数。哈希算法与游戏一致：h = h * 53 + byte。
struct AuraSet {
    std::vector<std::uint32_t> friendly;  // .living_other_enemy_buffs
    std::vector<std::uint32_t> hostile;   // .living_hero_buff_instance_ids

    bool empty() const { return friendly.empty() && hostile.empty(); }
};

// 键是小写职业 id（heroes/<class>/<class>.info.darkest 的目录名）。
using AuraMap = std::unordered_map<std::string, AuraSet>;

// 单行 info 文本里的解析结果；一行 battle_modifier: 可以同时含两个键。
struct LineResult {
    bool matched = false;
    bool hasFriendly = false;
    bool hasHostile = false;
    std::vector<std::uint32_t> friendly;
    std::vector<std::uint32_t> hostile;
};

std::string Lower(std::string s);
std::uint32_t HashId(std::string_view s);

// 解析一行：找键，然后按游戏的规则读最多 8 个 token；遇到以 '.' 开头的 token 停止。
LineResult ParseInfoLine(std::string_view line);

// 把整份 info 文本里出现的光环参数合并进 set（多行按先后覆盖）。
void ParseInfoText(const std::string& text, AuraSet& set);

// 兜底扫描：本体 -> workshop -> 本地 MOD，按目录名字典序、文件级 last-wins。
// 启动期还没有存档 mod 列表，只能用这个；进存档后会用 LoadRulesOrdered 重扫。
void LoadRules(const std::wstring& gameRoot, AuraMap& rules);

// 按游戏真实 mod 加载顺序扫描：本体最先，然后 modDirs 按 applied 列表顺序
// （索引小 = 上面 = 先加载，索引大 = 下面 = 后加载）。文件级 last-wins，
// 下面的覆盖上面的。会先清空 rules。
void LoadRulesOrdered(const std::wstring& gameRoot,
    const std::vector<std::wstring>& modDirs, AuraMap& rules);

// 从英雄对象读职业 id（Actor+0x1320 -> ActorClass+8 的内嵌 char[0x40]），失败返回 false。
bool ReadClassId(const void* actor, char out[64]);

}  // namespace HeroAura
