#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace LevelUpBuff {

// 一次升级要附加的 buff 规则。buff 本体由数据 MOD 在 *.buffs.json 里定义，
// 这里只按 id 引用；游戏自己的 Buff 库负责定义/存档/刷新。
struct BuffRule {
    std::string id;                 // buff id（原始大小写）
    std::uint32_t hash = 0;         // h = h*53 + c（uint32）
    std::vector<int> levels;        // 空 = 每次升级都加；非空 = 到达其中任一等级时加
    int source = 22;                // Buff::Source 索引，默认 bsrc_town_event（进存档、回城不清）
    int sourcedata = 0;             // 来源附带的数值
    bool stack = false;             // true = 每次符合等级的升级都再加一条（默认按 id 去重）
};

using BuffRuleMap = std::unordered_map<std::string, std::vector<BuffRule>>;

inline constexpr int kDefaultSource = 22;   // bsrc_town_event: save=1, b46=0（回城不清）
inline constexpr int kMinLevel = 1;
inline constexpr int kMaxLevel = 20;
inline constexpr int kMinSource = 0;
inline constexpr int kMaxSource = 33;

// 与 effect 里的 .buff_source_type 一致：bsrc_xxx，也可省略前缀。
// 输入可以是名字（bsrc_town_event / town_event）或兼容旧写法的数字。
bool ParseBuffSource(std::string_view token, int& out);
std::string_view BuffSourceName(int value);

struct InfoLineResult {
    bool matched = false;           // 行首是 level_up_buff:
    bool valid = false;             // 解析出至少一个合法 buff id
    std::vector<BuffRule> rules;    // 一行可写多个 buff：遇到下一个 .id 就收束上一条
};

// 与游戏一致的 id 哈希：h = h*53 + c，uint32 截断。
std::uint32_t HashId(std::string_view id);

// 解析一行 .info.darkest 文本：
//   level_up_buff: .id "my_buff" .level 2 .level 4 .source bsrc_town_event .stack true
//   level_up_buff: my_buff .level 3                    （裸 id）
//   level_up_buff: .id "a" "b" .level 2                 （一个 .id 接多个 buff）
//   level_up_buff: .id "a" .id "a" .level 2             （同 id 两条规则，叠两份）
// 大小写不敏感；token 之间可用空白或逗号分隔。
InfoLineResult ParseInfoLine(std::string_view line);

// 读取一个职业文件；同一文件内相同 id 每出现一次就追加一条规则（可叠多份）。
void ParseInfoFile(const std::wstring& path, const std::string& classId, BuffRuleMap& rules);

// 递归扫描根目录下 heroes/<class>/<class>.info.darkest；根按调用顺序后者覆盖前者。
void ScanHeroesRoot(const std::wstring& root, BuffRuleMap& rules);

// 依次扫描 <game>/heroes、steam workshop、<game>/mods。
void LoadRules(const std::wstring& gameRoot, BuffRuleMap& rules);

std::string Lower(std::string s);

// 从任意地址读一段内嵌的 id 字符串（ActorClass+8 是 char[0x40]，不是指针）。
bool ReadInlineId(const void* p, char out[64]);

}  // namespace LevelUpBuff
