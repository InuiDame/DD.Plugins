#pragma once

#include "Config.h"
#include "Rules.h"

#include <cstdint>

namespace HeroAura::Hooks {

// 全部校验通过才写唯一一个 detour；失败时游戏代码一个字节都不改。
// base 是主模块运行时基址，所有地址都是 base + RVA。
bool Install(const AuraMap& rules, const Config::Data& cfg, std::uintptr_t base,
    const std::wstring& gameRoot);

// 读档后调用：按存档 mod 加载顺序重扫规则。启动期读不到 mod 列表，
// 只有进了存档才有 applied_ugcs_1_0。返回是否实际刷新了规则。
bool RefreshRulesFromGameRoot(std::uintptr_t base);

}  // namespace HeroAura::Hooks
