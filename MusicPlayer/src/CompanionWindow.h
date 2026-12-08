#pragma once

#include <cstdint>
#include <string>

namespace MusicPlayer::CompanionWindow
{
	struct Options
	{
		std::string host = "127.0.0.1";
		std::uint16_t port = 17322;
		bool         showOnStart = true;
		std::string  configPath;   // 设置层写回 MusicPlayer.cfg
	};

	void Start(const Options& a_options);
	void Stop();
	bool IsRunning();
	// DllMain 卸载时调用：置停止标志并 detach，不 join（loader lock 下 join 会死锁）。
	void DetachOnExit();
}
