#pragma once

#include <string>

namespace HeroAura::Config {

enum class TargetSide { Heroes, Monsters };

struct Data {
    bool enabled = true;       // 没有配置任何英雄光环时插件本来就不做事
    bool debug = false;
    bool includeSelf = false;  // 友方光环是否包含施加者自己（游戏对怪物排除自己）
    // 英雄光环 tray 图标扩展；出问题可在 cfg 里设 0 关掉。
    bool trayIcons = true;
    TargetSide friendlyTarget = TargetSide::Heroes;   // .living_other_enemy_buffs → 其他英雄
    TargetSide hostileTarget = TargetSide::Heroes;    // .living_hero_buff_instance_ids → 英雄（含自己）
};

// 宽路径：cfg 位于玩家安装目录下，路径可能含非 ACP 字符。
bool Load(const std::wstring& path, Data& data);

}  // namespace HeroAura::Config
