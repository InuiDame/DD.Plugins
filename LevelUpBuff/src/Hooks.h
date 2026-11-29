#pragma once

#include "Rules.h"

namespace LevelUpBuff::Hooks
{

// 返回 true 表示已安装升级附加 buff 的 detour。
bool Install(const BuffRuleMap& rules);

}  // namespace LevelUpBuff::Hooks
