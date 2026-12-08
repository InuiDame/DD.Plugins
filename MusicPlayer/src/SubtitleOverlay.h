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
		std::string color = "F0E8D6"; // 歌词颜色，6 位十六进制 RGB
		bool        karaoke = false;  // 卡拉OK：当前行按进度渐亮
	};

	// 启动字幕层线程；失败只记日志，由调用方继续播放。
	void Start(const Options& a_options);
	void Stop();
	// DllMain 卸载时调用：置停止标志并 detach，不 join（loader lock 下 join 会死锁）。
	void DetachOnExit();

	// 传入 UTF-8 歌词行；空串隐藏字幕层。
	void SetLyric(std::string_view a_utf8);
	void SetError(std::string_view a_utf8);

	// 设置面板可即时开关/移动字幕，无需重启游戏。
	void SetEnabled(bool a_enabled);
	void SetPosition(std::string_view a_position);

	// 歌词颜色、卡拉OK 开关与当前行进度（0..1），由桥接随状态下发。
	void SetColor(std::string_view a_hex);
	void SetKaraoke(bool a_enabled);
	void SetProgress(float a_progress);
}
