#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MusicPlayer
{
	// 纯配置逻辑：不依赖 DKUtil / Windows，便于离线单测。
	struct Config
	{
		bool         enabled        = true;   // 随游戏默认启动；玩家可在 cfg 里改 0 空转
		bool         muteGameMusic  = true;
		bool         restoreOnStop  = true;
		bool         hotkeys        = true;
		bool         autoStartBridge = true;   // 随游戏自动静默启动本地桥接
		bool         showPanelOnStart = true;  // 随游戏显示 Win32 原生控制面板
		bool         lyricSubtitle = true;     // 歌词走游戏原生风格字幕层
		std::string  lyricSubtitlePosition = "top"; // top | bottom
		std::string  lyricColor = "F0E8D6"; // 歌词颜色，6 位 RGB
		bool         lyricKaraoke = false; // 卡拉OK：当前行按进度渐亮
		bool         lyricTranslation = false; // 显示中文翻译行
		std::string  playMode = "sequence"; // sequence | shuffle | loop
		std::string  busPaths       = "bus:/music,bus:/Music,bus:/Master/Music,bus:/Master/music";
		std::string  bridgeHost     = "127.0.0.1";
		std::uint16_t bridgePort    = 17321;
		std::uint16_t bridgeUiPort  = 17322;
		std::string  bridgePython   = "";      // 留空则自动搜索 pythonw.exe / python.exe
		float        volume         = 0.5f;   // 默认 50%
	};

	Config DefaultConfig();

	// 解析 key=value；未知键与非法值进 warnings，不抛异常。
	Config ParseConfig(std::string_view a_text, std::vector<std::string>* a_warnings = nullptr);

	// 首次生成的用户 cfg 内容；包含每一个键的显式值与注释。
	std::string ConfigTemplate();

	// 文件不存在时写模板并返回默认配置；存在时只读，绝不覆盖。
	bool LoadConfig(const std::filesystem::path& a_path, Config& a_out, std::vector<std::string>* a_warnings = nullptr);

	// 原生设置层写回 cfg：只替换已有键，不覆盖玩家其他配置/注释。
	bool UpdateConfigFile(const std::filesystem::path& a_path,
		const std::vector<std::pair<std::string, std::string>>& a_values);

	// 按逗号切分并去掉空白；返回顺序即探测顺序。
	std::vector<std::string> SplitPaths(std::string_view a_value);

	// exe = <root>\_windows\win64\Darkest.exe -> <root>；返回 win64 目录给调用方放 fmod.dll。
	// 抽成纯函数是为了离线单测能覆盖「少算一层」这种回归。
	std::filesystem::path GameRootFromExe(const std::filesystem::path& a_exe);
}
