#pragma once

#include <string>
#include <string_view>

namespace MusicPlayer::SubtitleOverlay
{
	struct Options
	{
		bool        enabled = true;
		std::string position = "top"; // top | bottom，跟随游戏字幕设置
		std::string gameRoot;         // 用于读取 shared/subtitles/subtitle_bg.png
	};

	// 启动字幕层线程；失败只记日志，由调用方继续播放。
	void Start(const Options& a_options);
	void Stop();

	// 传入 UTF-8 歌词行；空串隐藏字幕层。
	void SetLyric(std::string_view a_utf8);
	void SetError(std::string_view a_utf8);

	// 设置面板可即时开关/移动字幕，无需重启游戏。
	void SetEnabled(bool a_enabled);
	void SetPosition(std::string_view a_position);
}
