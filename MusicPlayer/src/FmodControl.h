#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace MusicPlayer::FmodControl
{
	struct Stats
	{
		std::uint64_t hookCalls   = 0;  // 无条件计数：0 表示 IAT 替换没生效
		std::uint64_t busFound    = 0;
		std::uint64_t muteChanges = 0;
		std::uint64_t failures    = 0;
	};

	// 全有或全无：找不到导入槽 / 槽值不符 / 缺少 FMOD 导出时一个字节都不写。
	bool Install(std::string_view a_busPathsCsv);

	// 返回游戏 Studio System 底层的 low-level System（由 hook 捕获后惰性解析）。
	// 未安装 hook 或游戏尚未调用 Update 时返回 nullptr。
	void* GetCoreSystem();

	// 由控制线程设置；真正调用 FMOD 发生在游戏的音频线程（hook 内）。
	void SetMuteRequested(bool a_value);

	// 恢复总线并把 IAT 槽写回原值。只在插件控制线程调用，不在 DllMain 里调用。
	void Shutdown();

	Stats GetStats();
}
