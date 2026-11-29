#pragma once

#include "Config.h"
#include "Rules.h"

#include <cstdint>

namespace HeroAura::Hooks {

// 全部校验通过才写唯一一个 detour；失败时游戏代码一个字节都不改。
// base 是主模块运行时基址，所有地址都是 base + RVA。
bool Install(const AuraMap& rules, const Config::Data& cfg, std::uintptr_t base);

}  // namespace HeroAura::Hooks
