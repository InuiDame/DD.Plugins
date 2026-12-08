#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace MusicPlayer::Protocol
{
	enum class State : std::uint8_t
	{
		Stopped = 0,
		Playing = 1,
		Paused  = 2,
	};

	struct Status
	{
		State       state       = State::Stopped;
		std::string title;
		std::string artist;
		std::string source;
		std::string id;
		std::string path;  // 本地文件路径或桥接服务缓存的音频路径；为空表示无可播放内容
		std::uint64_t posMs      = 0;
		std::uint64_t durationMs = 0;
		float         volume     = 0.5f;  // 桥接下发的播放音量（0..1），默认 50%
		std::string   hint;                // 常驻信息提示，只在控制台显示
		std::string   error;               // 带 15 秒 TTL 的播放错误，进字幕层
		std::string   lyric;               // 当前歌词行（含可选的中文翻译行），送入字幕层
		float         lyricProgress = 0.0f; // 当前行内进度 0..1，卡拉OK 渐变用
		std::string   lyricColor = "F0E8D6"; // 歌词颜色，6 位十六进制 RGB
		bool          lyricKaraoke = false; // 卡拉OK 逐字渐变
		std::string   playMode = "sequence"; // sequence | shuffle | loop
		bool          muteGameMusic = true;
		bool          lyricSubtitle = true;
		std::string   lyricPosition = "top"; // top | bottom
	};

	enum class Command : std::uint8_t
	{
		Hello = 0,
		Toggle,
		Next,
		Prev,
		Pause,
		Stop,
		Volume,
		Pos,   // 播放进度（毫秒），用于推进歌词
		Mode,  // 切换顺序 / 随机 / 循环播放模式
	};

	std::string_view ToString(Command a_command);
	std::optional<Command> ParseCommand(std::string_view a_text);

	// 插件 -> 桥接服务：一行一个 JSON。
	std::string MakeMessage(Command a_command, std::string_view a_arg = {});

	// 桥接服务 -> 插件：解析 status；格式错误返回 nullopt 并写明原因。
	std::optional<Status> ParseStatus(std::string_view a_line, std::string* a_error = nullptr);

	// 供桥接服务与单测共用的序列化，保证两侧字段一致。
	std::string MakeStatus(const Status& a_status);
}
