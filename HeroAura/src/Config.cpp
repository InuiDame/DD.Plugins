#include "Config.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace HeroAura::Config {
namespace {

constexpr const char* kTemplate =
    "; HeroAura 配置。改动后需重启游戏。\n"
    "; enabled=0 时插件完全不安装 hook。\n"
    "enabled=1\n"
    "; debug=1 打开 DKUtil 的调试日志（可能很吵）。\n"
    "debug=0\n"
    "; .living_other_enemy_buffs 的目标：heroes（其他英雄，默认）或 monsters。\n"
    "friendly_target=heroes\n"
    "; .living_hero_buff_instance_ids 的目标：heroes（所有英雄，默认）或 monsters。\n"
    "hostile_target=heroes\n"
    "; 友方光环是否也作用于施加者自己（原版怪物光环排除自己）。\n"
    "include_self=0\n"
    "; 英雄光环 tray 图标扩展。若进战斗闪退，改成 0 可立即关闭图标而保留 buff。\n"
    "tray_icons=1\n";

std::string Trim(const std::string& s)
{
    const auto begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(begin, end - begin + 1);
}

std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool ParseBool(const std::string& value, bool& out)
{
    const std::string v = Lower(Trim(value));
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

}  // namespace

bool Load(const std::wstring& path, Data& data)
{
    const std::filesystem::path p(path);
    const std::string display = DdPath::Utf8(p);

    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) {
        if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        if (!out) {
            WARN("cannot create cfg template: {}", display);
            return false;
        }
        out << kTemplate;
        INFO("cfg template written: {}", display);
        return true;  // 用内置默认值
    }

    std::ifstream in(p, std::ios::binary);
    if (!in) {
        WARN("cannot read cfg: {}", display);
        return false;
    }

    std::string line;
    while (std::getline(in, line)) {
        const std::string trimmed = Trim(line);
        if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#') continue;
        const auto eq = trimmed.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Lower(Trim(trimmed.substr(0, eq)));
        const std::string value = Trim(trimmed.substr(eq + 1));

        if (key == "enabled") {
            if (!ParseBool(value, data.enabled)) WARN("cfg: invalid enabled='{}', ignoring", value);
        } else if (key == "debug") {
            if (!ParseBool(value, data.debug)) WARN("cfg: invalid debug='{}', ignoring", value);
        } else if (key == "include_self") {
            if (!ParseBool(value, data.includeSelf)) WARN("cfg: invalid include_self='{}', ignoring", value);
        } else if (key == "tray_icons") {
            if (!ParseBool(value, data.trayIcons)) WARN("cfg: invalid tray_icons='{}', ignoring", value);
        } else if (key == "friendly_target") {
            const std::string v = Lower(value);
            if (v == "heroes") data.friendlyTarget = TargetSide::Heroes;
            else if (v == "monsters") data.friendlyTarget = TargetSide::Monsters;
            else WARN("cfg: invalid friendly_target='{}', ignoring", value);
        } else if (key == "hostile_target") {
            const std::string v = Lower(value);
            if (v == "monsters") data.hostileTarget = TargetSide::Monsters;
            else if (v == "heroes") data.hostileTarget = TargetSide::Heroes;
            else WARN("cfg: invalid hostile_target='{}', ignoring", value);
        } else {
            WARN("cfg: unknown key '{}', ignoring", key);
        }
    }
    return true;
}

}  // namespace HeroAura::Config
