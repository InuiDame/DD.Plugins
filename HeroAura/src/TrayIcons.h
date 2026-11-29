#pragma once

#include "Rules.h"

#include <cstdint>

namespace HeroAura::TrayIcons {

// 让英雄光环用 heroes\<职业>\ui\<职业>.tray_battle_modifier_buff.png 等三张图。
// 只改 tray 图标查表的两个调用点；查表函数本体（4DE3E0）不加 detour。
bool Install(const AuraMap& rules, std::uintptr_t base);

}  // namespace HeroAura::TrayIcons
