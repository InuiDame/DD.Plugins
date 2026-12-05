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
}
