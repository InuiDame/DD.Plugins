// 离线单测：不加载 DLL、不启动游戏、不碰真实二进制。
#include "Config.h"
#include "PeUtils.h"
#include "Protocol.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{
	int g_failures = 0;

	void Check(bool a_condition, const char* a_name)
	{
		if (!a_condition) {
			++g_failures;
			std::printf("FAIL: %s\n", a_name);
		} else {
			std::printf("PASS: %s\n", a_name);
		}
	}

	template <typename T>
	void WriteAt(std::vector<std::uint8_t>& a_image, std::size_t a_offset, const T& a_value)
	{
		if (a_image.size() < a_offset + sizeof(T)) {
			a_image.resize(a_offset + sizeof(T));
		}
		std::memcpy(a_image.data() + a_offset, &a_value, sizeof(T));
	}

	void WriteString(std::vector<std::uint8_t>& a_image, std::size_t a_offset, const std::string& a_text)
	{
		if (a_image.size() < a_offset + a_text.size() + 1) {
			a_image.resize(a_offset + a_text.size() + 1);
		}
		std::memcpy(a_image.data() + a_offset, a_text.data(), a_text.size());
		a_image[a_offset + a_text.size()] = 0;
	}

	std::vector<std::uint8_t> MakeFakeImage(std::uintptr_t a_slotValue)
	{
		std::vector<std::uint8_t> image(0x1400, 0);

		WriteAt<std::uint16_t>(image, 0, 0x5A4D);      // MZ
		WriteAt<std::uint32_t>(image, 0x3C, 0x80);     // e_lfanew
		WriteAt<std::uint32_t>(image, 0x80, 0x00004550); // PE\0\0
		WriteAt<std::uint16_t>(image, 0x84 + 2, 1);    // NumberOfSections
		WriteAt<std::uint16_t>(image, 0x84 + 16, 0xF0);// SizeOfOptionalHeader
		constexpr std::size_t optional = 0x84 + 20;
		WriteAt<std::uint16_t>(image, optional, 0x20B); // PE32+
		// 真实 PE 的 linker version 非 0；早期实现用 4 字节读 Magic 会误判。
		WriteAt<std::uint8_t>(image, optional + 2, 0x0E);
		WriteAt<std::uint8_t>(image, optional + 3, 0x33);
		const auto dirs = optional + 112;
		WriteAt<std::uint32_t>(image, dirs + 8, 0x1000); // IMPORT RVA

		// IMAGE_IMPORT_DESCRIPTOR
		WriteAt<std::uint32_t>(image, 0x1000, 0x1100); // OriginalFirstThunk
		WriteAt<std::uint32_t>(image, 0x1000 + 12, 0x1040); // Name
		WriteAt<std::uint32_t>(image, 0x1000 + 16, 0x1200); // FirstThunk
		WriteString(image, 0x1040, "fmodstudio.dll");

		const std::string name = "?update@System@Studio@FMOD@@QEAA?AW4FMOD_RESULT@@XZ";
		WriteAt<std::uint16_t>(image, 0x1060, 0); // hint
		WriteString(image, 0x1062, name);
		WriteAt<std::uint64_t>(image, 0x1100, 0x1060);
		WriteAt<std::uint64_t>(image, 0x1108, 0);
		WriteAt<std::uint64_t>(image, 0x1200, a_slotValue);
		WriteAt<std::uint64_t>(image, 0x1208, 0);
		return image;
	}
}

int main()
{
	using namespace std::literals;
	using namespace MusicPlayer;

	// ---- Config ----
	const auto defaults = DefaultConfig();
	Check(defaults.enabled, "default enabled=1");
	Check(defaults.muteGameMusic && defaults.restoreOnStop && defaults.hotkeys, "default safety flags");
	Check(defaults.bridgePort == 17321, "default bridge port");
	Check(defaults.autoStartBridge && defaults.showPanelOnStart, "default mod-like autostart");
	Check(defaults.bridgeUiPort == 17322 && defaults.bridgePython.empty(), "default ui port and auto python");
	Check(defaults.lyricColor == "F0E8D6" && !defaults.lyricKaraoke && !defaults.lyricTranslation,
		"default lyric color/karaoke/translation");
	Check(defaults.playMode == "sequence", "default play mode is sequence");

	std::vector<std::string> warnings;
	const auto parsed = ParseConfig(R"(
# comment
enabled = 1
mute_game_music=0
bridge_port=99999
volume=2.0
unknown_key=1
music_bus_paths=bus:/music, bus:/Music,,
auto_start_bridge=0
show_panel_on_start=0
bridge_ui_port=18080
bridge_python=C:/Python/pythonw.exe
lyric_color=FFD700
lyric_karaoke=1
lyric_translation=1
play_mode=shuffle
)", &warnings);
	Check(parsed.enabled, "parse enabled=1");
	Check(!parsed.muteGameMusic, "parse mute_game_music=0");
	Check(parsed.bridgePort == defaults.bridgePort, "invalid port falls back");
	Check(parsed.volume == defaults.volume, "invalid volume falls back");
	Check(warnings.size() == 3, "three warnings for three bad entries");
	Check(!parsed.autoStartBridge && !parsed.showPanelOnStart, "parse autostart flags");
	Check(parsed.bridgeUiPort == 18080, "parse bridge ui port");
	Check(parsed.bridgePython == "C:/Python/pythonw.exe", "parse explicit python path");
	Check(parsed.lyricColor == "FFD700" && parsed.lyricKaraoke && parsed.lyricTranslation,
		"parse lyric color/karaoke/translation");
	Check(parsed.playMode == "shuffle", "parse play mode");

	const auto templateText = ConfigTemplate();
	for (const auto key : { "enabled", "mute_game_music", "restore_on_stop", "hotkeys",
	                        "auto_start_bridge", "show_panel_on_start", "music_bus_paths",
	                        "bridge_host", "bridge_port", "bridge_ui_port", "bridge_python", "volume",
	                        "lyric_subtitle", "lyric_subtitle_position", "lyric_color",
	                        "lyric_karaoke", "lyric_translation", "play_mode" }) {
		Check(templateText.find(key) != std::string::npos, std::string("template contains ").append(key).c_str());
	}

	const auto temp = std::filesystem::temp_directory_path() / "dd_musicplayer_cfg_test.cfg";
	std::error_code ec;
	std::filesystem::remove(temp, ec);
	Config loaded{};
	Check(LoadConfig(temp, loaded), "LoadConfig creates template");
	Check(loaded.enabled, "generated cfg keeps default on");
	{
		std::ofstream file{ temp, std::ios::binary | std::ios::trunc };
		file << "enabled=1\n";
	}
	Check(LoadConfig(temp, loaded), "LoadConfig reads existing cfg");
	Check(loaded.enabled, "existing cfg is honored");
	{
		std::ifstream file{ temp, std::ios::binary };
		const std::string content{ std::istreambuf_iterator<char>{ file }, std::istreambuf_iterator<char>{} };
		Check(content == "enabled=1\n", "existing cfg never overwritten");
	}
	Check(UpdateConfigFile(temp, { { "enabled", "1" }, { "lyric_subtitle", "0" }, { "volume", "0.5" } }),
		"UpdateConfigFile writes known keys");
	{
		std::ifstream file{ temp, std::ios::binary };
		const std::string content{ std::istreambuf_iterator<char>{ file }, std::istreambuf_iterator<char>{} };
		Check(content.find("lyric_subtitle=0") != std::string::npos && content.find("volume=0.5") != std::string::npos,
			"UpdateConfigFile updates existing values");
		const auto reparsed = ParseConfig(content);
		Check(reparsed.enabled && !reparsed.lyricSubtitle && reparsed.volume == 0.5f,
			"UpdateConfigFile output stays parseable");
	}
	std::filesystem::remove(temp, ec);

	const auto paths = SplitPaths(" bus:/music , , bus:/Music,");
	Check(paths.size() == 2 && paths[0] == "bus:/music" && paths[1] == "bus:/Music", "SplitPaths trims and skips empties");

	// 路径回归：曾经少算一层，把 cfg 写到 <root>\_windows\DDModLoader 而不是 <root>\DDModLoader
	const std::filesystem::path fakeExe =
		std::filesystem::path{ "C:" } / "games" / "DarkestDungeon" / "_windows" / "win64" / "Darkest.exe";
	Check(GameRootFromExe(fakeExe) == (std::filesystem::path{ "C:" } / "games" / "DarkestDungeon"),
		"GameRootFromExe points to game root, not _windows");

	// ---- PeUtils: 合成内存 PE 的 IAT 定位 ----
	constexpr std::uintptr_t kSentinel = 0x00007FF800001234ULL;
	auto image = MakeFakeImage(kSentinel);
	const auto updateName = "?update@System@Studio@FMOD@@QEAA?AW4FMOD_RESULT@@XZ"sv;
	const auto slot = FindImportSlot(image.data(), "fmodstudio.dll"sv, updateName);
	Check(slot.has_value(), "FindImportSlot finds IAT slot");
	if (slot) {
		Check(slot->rva == 0x1200, "IAT slot RVA correct");
		Check(slot->current == kSentinel, "IAT slot captures original value");
		Check(SlotMatches(*slot, kSentinel), "SlotMatches accepts expected value");
		Check(!SlotMatches(*slot, kSentinel + 1), "SlotMatches rejects mismatched value");
	}
	Check(!FindImportSlot(image.data(), "fmod.dll"sv, updateName), "wrong DLL name -> no slot");
	Check(!FindImportSlot(image.data(), "fmodstudio.dll"sv, "other"sv), "wrong import name -> no slot");
	Check(ImportDirectoryRva(image.data()) == 0x1000, "import directory RVA parsed");
	Check(!ImportDirectoryRva(nullptr), "null module -> no import dir");

	// ---- Protocol ----
	using namespace Protocol;
	Check(ParseCommand("next") == Command::Next, "parse command next");
	Check(ParseCommand("pos") == Command::Pos, "parse command pos");
	Check(ParseCommand("mode") == Command::Mode, "parse command mode");
	Check(MakeMessage(Command::Mode, "cycle").find("\"arg\":\"cycle\"") != std::string::npos,
		"mode command arg serialized");
	Check(ParseCommand("nope") == std::nullopt, "reject unknown command");
	Check(MakeMessage(Command::Volume, "0.05").find("\"arg\":\"0.05\"") != std::string::npos, "command arg serialized");

	Status status;
	status.state = State::Playing;
	status.title = "Test Song";
	status.artist = "Tester";
	status.source = "local";
	status.id = "42";
	status.path = "C:\\music\\test.mp3";
	status.posMs = 1234;
	status.durationMs = 5678;
	status.volume = 0.42f;
	status.hint = "已读取 QQ 账号「我喜欢」3496/3524 首";
	status.error = "「孤勇者」需要会员";
	status.lyric = "[00:12.00]歌词一行";
	status.muteGameMusic = false;
	status.lyricSubtitle = false;
	status.lyricPosition = "bottom";
	status.lyricProgress = 0.42f;
	status.lyricColor = "FFD700";
	status.lyricKaraoke = true;
	status.playMode = "loop";
	std::string error;
	const auto roundtrip = ParseStatus(MakeStatus(status), &error);
	Check(roundtrip.has_value(), "status roundtrip parses");
	if (roundtrip) {
		Check(roundtrip->state == State::Playing && roundtrip->path == status.path, "status path preserved");
		Check(roundtrip->posMs == 1234 && roundtrip->durationMs == 5678, "status timing preserved");
		Check(roundtrip->volume > 0.419f && roundtrip->volume < 0.421f, "status volume preserved");
		Check(roundtrip->hint == status.hint && roundtrip->lyric == status.lyric, "status hint and lyric preserved");
		Check(roundtrip->error == status.error && !roundtrip->error.empty(), "status play error kept separate from info hint");
		Check(!roundtrip->muteGameMusic && !roundtrip->lyricSubtitle && roundtrip->lyricPosition == "bottom",
			"status settings roundtrip for live apply");
		Check(roundtrip->lyricProgress > 0.41f && roundtrip->lyricProgress < 0.43f &&
			roundtrip->lyricColor == "FFD700" && roundtrip->lyricKaraoke && roundtrip->playMode == "loop",
			"status lyric display and play mode roundtrip");
	}
	const auto clamped = ParseStatus(R"({"t":"status","state":"playing","volume":2.5})", &error);
	Check(clamped.has_value() && clamped->volume == 1.0f, "status volume clamped to 1");
	const auto defaultVolume = ParseStatus(R"({"t":"status","state":"stopped"})", &error);
	Check(defaultVolume.has_value() && defaultVolume->volume == 0.5f, "status volume defaults to 50%");
	const auto badMode = ParseStatus(R"({"t":"status","play_mode":"weird"})", &error);
	Check(badMode.has_value() && badMode->playMode == "sequence", "invalid play mode falls back");
	Check(defaults.volume == 0.5f, "config default volume is 50%");
	Check(templateText.find("volume=0.5") != std::string::npos, "cfg template writes 50% default");
	Check(!ParseStatus("not json", &error) && !error.empty(), "malformed status reports error");
	Check(!ParseStatus("{\"t\":\"cmd\",\"cmd\":\"next\"}", &error), "command message is not a status");

	std::printf(g_failures ? "%d FAILURES\n" : "== ALL PASS ==\n", g_failures);
	return g_failures ? 1 : 0;
}
