#include "Config.h"

#include <charconv>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace MusicPlayer
{
	namespace
	{
		std::string_view Trim(std::string_view a_value)
		{
			const auto first = a_value.find_first_not_of(" \t\r\n");
			if (first == std::string_view::npos) {
				return {};
			}
			const auto last = a_value.find_last_not_of(" \t\r\n");
			return a_value.substr(first, last - first + 1);
		}

		bool ParseBool(std::string_view a_value, bool& a_out)
		{
			const auto v = Trim(a_value);
			if (v == "1" || v == "true" || v == "yes" || v == "on") {
				a_out = true;
				return true;
			}
			if (v == "0" || v == "false" || v == "no" || v == "off") {
				a_out = false;
				return true;
			}
			return false;
		}

		bool ParseU16(std::string_view a_value, std::uint16_t& a_out)
		{
			std::uint32_t value = 0;
			const auto v = Trim(a_value);
			const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), value);
			if (ec != std::errc{} || end != v.data() + v.size() || value == 0 || value > 65535) {
				return false;
			}
			a_out = static_cast<std::uint16_t>(value);
			return true;
		}

		bool ParseFloat(std::string_view a_value, float& a_out)
		{
			std::string buffer{ Trim(a_value) };
			char*       end = nullptr;
			const auto  value = std::strtof(buffer.c_str(), &end);
			if (end != buffer.c_str() + buffer.size() || value < 0.0f || value > 1.0f) {
				return false;
			}
			a_out = value;
			return true;
		}
	}

	Config DefaultConfig()
	{
		return Config{};
	}

	Config ParseConfig(std::string_view a_text, std::vector<std::string>* a_warnings)
	{
		Config result = DefaultConfig();
		std::istringstream stream{ std::string{ a_text } };
		std::string        line;

		while (std::getline(stream, line)) {
			const auto clean = Trim(line);
			if (clean.empty() || clean.front() == '#' || clean.front() == ';') {
				continue;
			}
			const auto eq = clean.find('=');
			if (eq == std::string_view::npos) {
				if (a_warnings) {
					a_warnings->push_back(std::format("ignore malformed line: {}", std::string{ clean }));
				}
				continue;
			}

			const auto key = Trim(clean.substr(0, eq));
			const auto val = Trim(clean.substr(eq + 1));
			bool       ok = true;

			if (key == "enabled") {
				ok = ParseBool(val, result.enabled);
			} else if (key == "mute_game_music") {
				ok = ParseBool(val, result.muteGameMusic);
			} else if (key == "restore_on_stop") {
				ok = ParseBool(val, result.restoreOnStop);
			} else if (key == "hotkeys") {
				ok = ParseBool(val, result.hotkeys);
			} else if (key == "auto_start_bridge") {
				ok = ParseBool(val, result.autoStartBridge);
			} else if (key == "show_panel_on_start") {
				ok = ParseBool(val, result.showPanelOnStart);
			} else if (key == "lyric_subtitle") {
				ok = ParseBool(val, result.lyricSubtitle);
			} else if (key == "lyric_subtitle_position") {
				const auto v = Trim(val);
				if (v == "top" || v == "bottom") {
					result.lyricSubtitlePosition = std::string{ v };
				} else {
					ok = false;
				}
			} else if (key == "lyric_color") {
				const auto v = Trim(val);
				bool valid = v.size() == 6;
				for (const char ch : v) {
					const bool hex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
						(ch >= 'A' && ch <= 'F');
					if (!hex) { valid = false; break; }
				}
				if (valid) {
					result.lyricColor = std::string{ v };
				} else {
					ok = false;
				}
			} else if (key == "lyric_karaoke") {
				ok = ParseBool(val, result.lyricKaraoke);
			} else if (key == "lyric_translation") {
				ok = ParseBool(val, result.lyricTranslation);
			} else if (key == "play_mode") {
				const auto v = Trim(val);
				if (v == "sequence" || v == "shuffle" || v == "loop") {
					result.playMode = std::string{ v };
				} else {
					ok = false;
				}
			} else if (key == "music_bus_paths") {
				if (val.empty()) {
					ok = false;
				} else {
					result.busPaths = std::string{ val };
				}
			} else if (key == "bridge_host") {
				if (val.empty()) {
					ok = false;
				} else {
					result.bridgeHost = std::string{ val };
				}
			} else if (key == "bridge_port") {
				ok = ParseU16(val, result.bridgePort);
			} else if (key == "bridge_ui_port") {
				ok = ParseU16(val, result.bridgeUiPort);
			} else if (key == "bridge_python") {
				if (val.empty()) {
					result.bridgePython.clear();
				} else {
					result.bridgePython = std::string{ val };
				}
			} else if (key == "volume") {
				ok = ParseFloat(val, result.volume);
			} else {
				if (a_warnings) {
					a_warnings->push_back(std::format("unknown key: {}", std::string{ key }));
				}
				continue;
			}

			if (!ok && a_warnings) {
				a_warnings->push_back(std::format("invalid value for {}: {}", std::string{ key }, std::string{ val }));
			}
		}

		return result;
	}

	std::string ConfigTemplate()
	{
		// 三处写值之一：模板中显式写出代码默认值，不允许隐式生效。
		return R"(# MusicPlayer 配置
# 改完需要重启游戏。任何一项改错都会回落到代码默认值并写警告。

# 1 = 随游戏启动（默认）；0 = 插件完全空转
enabled=1

# 本插件播放时静音游戏自身的音乐总线；音效（sfx）不受影响
mute_game_music=1

# 停止播放后恢复游戏音乐总线音量
restore_on_stop=1

# 游戏内热键（Ctrl+Alt+ Left/Right/Up/Down/Home/End；Ctrl+Alt+M 显示/隐藏面板）
hotkeys=1

# 随游戏自动启动/退出本地桥接（放在 mods/MusicPlayer/bridge/）
auto_start_bridge=1

# 启动时显示 Win32 原生控制面板；改 0 则用 Ctrl+Alt+M 呼出
show_panel_on_start=1

# FMOD Studio 总线候选路径，按Order探测，取第一个 GetBus 成功的
music_bus_paths=bus:/all_sum/music,bus:/music,bus:/Music,bus:/Master/Music,bus:/Master/music

# 本地桥接服务（bridge.py）地址
bridge_host=127.0.0.1
bridge_port=17321
bridge_ui_port=17322

# Python 解释器绝对路径；留空自动查找 pythonw.exe / python.exe
bridge_python=

# 本插件播放音量 0..1（默认 50%；播放器音量条调整后自动保存）
volume=0.5

# 歌词使用游戏原生风格字幕层（游戏字幕位置/配色），0 = 只在面板显示
lyric_subtitle=1

# 歌词字幕位置：top = 屏幕上方，bottom = 屏幕下方
lyric_subtitle_position=top

# 歌词颜色（6 位 RGB，如 F0E8D6）；卡拉OK = 当前行按进度渐亮；翻译 = 显示中文翻译行
lyric_color=F0E8D6
lyric_karaoke=0
lyric_translation=0

# 播放模式：sequence 顺序 / shuffle 随机 / loop 循环
play_mode=sequence
)";
	}

	bool LoadConfig(const std::filesystem::path& a_path, Config& a_out, std::vector<std::string>* a_warnings)
	{
		std::error_code ec;

		if (!std::filesystem::exists(a_path, ec)) {
			std::ofstream file{ a_path, std::ios::binary | std::ios::trunc };
			if (!file) {
				if (a_warnings) {
					a_warnings->push_back(std::format("cannot create config: {}", a_path.string()));
				}
				a_out = DefaultConfig();
				return false;
			}
			file << ConfigTemplate();
			a_out = DefaultConfig();
			return true;
		}

		std::ifstream file{ a_path, std::ios::binary };
		if (!file) {
			if (a_warnings) {
				a_warnings->push_back(std::format("cannot read config: {}", a_path.string()));
			}
			a_out = DefaultConfig();
			return false;
		}

		std::ostringstream buffer;
		buffer << file.rdbuf();
		a_out = ParseConfig(buffer.str(), a_warnings);
		return true;
	}

	bool UpdateConfigFile(const std::filesystem::path& a_path,
		const std::vector<std::pair<std::string, std::string>>& a_values)
	{
		std::ifstream input{ a_path, std::ios::binary };
		if (!input) {
			return false;
		}
		std::ostringstream buffer;
		buffer << input.rdbuf();
		std::vector<std::string> lines;
		{
			std::istringstream stream{ buffer.str() };
			std::string line;
			while (std::getline(stream, line)) {
				lines.push_back(line);
			}
		}

		for (const auto& [key, value] : a_values) {
			bool replaced = false;
			for (auto& line : lines) {
				const auto clean = Trim(line);
				if (clean.empty() || clean.front() == '#' || clean.front() == ';') {
					continue;
				}
				const auto eq = clean.find('=');
				if (eq == std::string_view::npos || Trim(clean.substr(0, eq)) != key) {
					continue;
				}
				line = key + "=" + value;
				replaced = true;
				break;
			}
			if (!replaced) {
				lines.push_back(key + "=" + value);
			}
		}

		std::ofstream output{ a_path, std::ios::binary | std::ios::trunc };
		if (!output) {
			return false;
		}
		for (const auto& line : lines) {
			output << line << '\n';
		}
		return output.good();
	}

	std::filesystem::path GameRootFromExe(const std::filesystem::path& a_exe)
	{
		// <root>\_windows\win64\Darkest.exe
		// parent^1 = <root>\_windows\win64
		// parent^2 = <root>\_windows
		// parent^3 = <root>  <- DDModLoader\cfg 与 DDModLoader\log 挂在这里
		return a_exe.parent_path().parent_path().parent_path();
	}

	std::vector<std::string> SplitPaths(std::string_view a_value)
	{
		std::vector<std::string> result;
		std::size_t              start = 0;

		while (start <= a_value.size()) {
			const auto comma = a_value.find(',', start);
			const auto part = Trim(a_value.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start));
			if (!part.empty()) {
				result.emplace_back(part);
			}
			if (comma == std::string_view::npos) {
				break;
			}
			start = comma + 1;
		}

		return result;
	}
}
