#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace MusicPlayer::Playback
{
	struct Stats
	{
		std::uint64_t initializes = 0;
		std::uint64_t plays       = 0;
		std::uint64_t failures    = 0;
		bool          ready       = false;
	};

	// 用游戏目录里的 fmod.dll 建一个独立的 low-level System，不碰游戏的 Studio System。
	bool Initialize(const std::filesystem::path& a_gameWin64Dir, float a_volume);
	bool Play(std::string_view a_pathUtf8);
	void Pause(bool a_value);
	void Stop();
	void SetVolume(float a_volume);
	void Update();
	std::uint64_t GetPositionMs(); // 当前播放位置（毫秒），失败返回 0
	void Shutdown();
	Stats GetStats();
}
