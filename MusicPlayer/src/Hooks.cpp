#include "Hooks.h"

#include "BridgeClient.h"
#include "BridgeLauncher.h"
#include "CompanionWindow.h"
#include "Config.h"
#include "FmodControl.h"
#include "PCH.h"
#include "Playback.h"
#include "SubtitleOverlay.h"

namespace MusicPlayer::Hooks
{
	namespace
	{
		void*                    g_module = nullptr;
		std::atomic<bool>        g_enabled{ false };
		bool                     g_muteGameMusic = true;
		std::string              g_currentPath;
		std::string              g_currentTitle;
		std::mutex               g_titleMutex;   // OnStatus 写、DiagLoop 读，避免 std::string 数据竞争
		std::thread              g_diagThread;
		std::atomic<bool>        g_diagStop{ false };
		std::thread              g_playbackThread;
		std::atomic<bool>        g_playbackStop{ false };
		BridgeClient::Client     g_client;

		std::filesystem::path GamePaths(std::filesystem::path& a_gameRoot)
		{
			wchar_t buffer[MAX_PATH]{};
			const auto length = ::GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			const auto exe = std::filesystem::path{ std::wstring{ buffer, length } };
			a_gameRoot = GameRootFromExe(exe);
			return exe.parent_path(); // win64：fmod.dll 在这里
		}

		void OnStatus(const Protocol::Status& a_status)
		{
			{
				std::lock_guard<std::mutex> lock{ g_titleMutex };
				g_currentTitle = a_status.title;
			}

			// 设置面板的改动由桥接随状态下发，立即生效，无需重启游戏。
			g_muteGameMusic = a_status.muteGameMusic;
			SubtitleOverlay::SetEnabled(a_status.lyricSubtitle);
			SubtitleOverlay::SetPosition(a_status.lyricPosition);
			SubtitleOverlay::SetColor(a_status.lyricColor);
			SubtitleOverlay::SetKaraoke(a_status.lyricKaraoke);
			SubtitleOverlay::SetProgress(a_status.lyricProgress);

			// 字幕层只显示歌词。播放错误改由播放器面板独立提示行显示，不占用歌词位置。
			SubtitleOverlay::SetLyric(a_status.lyric);

			// 音量由桥接统一持有，任何状态推送都同步到本地 FMOD 通道。
			Playback::SetVolume(a_status.volume);

			const bool playing = a_status.state == Protocol::State::Playing;
			FmodControl::SetMuteRequested(g_enabled.load() && g_muteGameMusic && playing);

			if (a_status.state == Protocol::State::Stopped) {
				Playback::Stop();
				g_currentPath.clear();
				return;
			}

			if (a_status.path.empty()) {
				WARN("bridge status has no playable path for '{}'", a_status.title);
				return;
			}

			if (a_status.path != g_currentPath) {
				if (Playback::Play(a_status.path)) {
					g_currentPath = a_status.path;
				}
			} else if (a_status.state == Protocol::State::Paused) {
				Playback::Pause(true);
			} else {
				Playback::Pause(false);
			}
		}

		// 独立 FMOD System 需要周期性 Update 才能推进流；
		// 借用游戏 System 时此调用是空操作（游戏自己每帧更新）。
		void PlaybackTickLoop()
		{
			try {
				std::uint64_t ticks = 0;
				while (!g_playbackStop.load()) {
					Playback::Update();
					// 每 40ms 回报本地 FMOD 播放位置：卡拉OK逐字渐亮需要比 500ms 更细的进度粒度。
					if (++ticks % 4 == 0) {
						g_client.Send(Protocol::Command::Pos,
							std::to_string(Playback::GetPositionMs()));
					}
					std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
				}
			} catch (const std::exception& error) {
				WARN("playback thread aborted: {}", error.what());
			} catch (...) {
				WARN("playback thread aborted by unknown exception");
			}
		}

		void DiagLoop()
		{
			try {
				while (!g_diagStop.load()) {
					std::this_thread::sleep_for(std::chrono::seconds{ 10 });
					if (g_diagStop.load()) {
						break;
					}
					const auto fmod = FmodControl::GetStats();
					const auto play = Playback::GetStats();
					const auto net = g_client.GetStats();
					std::string title;
					{
						std::lock_guard<std::mutex> lock{ g_titleMutex };
						title = g_currentTitle;
					}
					INFO("[DIAG] title='{}' fmod(hook={},bus={},mute={},fail={}) play(init={},plays={},fail={},ready={}) "
						 "bridge(conn={},reconn={},status={},cmd={},bad={},connected={})",
						title,
						fmod.hookCalls, fmod.busFound, fmod.muteChanges, fmod.failures,
						play.initializes, play.plays, play.failures, play.ready,
						net.connects, net.reconnects, net.statuses, net.commands, net.badLines, net.connected);
				}
			} catch (const std::exception& error) {
				WARN("diag thread aborted: {}", error.what());
			} catch (...) {
				WARN("diag thread aborted by unknown exception");
			}
		}
	}

	void SetModule(void* a_module)
	{
		g_module = a_module;
	}

	void Install()
	{
		std::filesystem::path gameRoot;
		const auto            win64 = GamePaths(gameRoot);

		const auto configPath = gameRoot / "DDModLoader" / "cfg" / "MusicPlayer.cfg";
		std::error_code ec;
		std::filesystem::create_directories(configPath.parent_path(), ec);

		std::vector<std::string> warnings;
		Config                   config;
		LoadConfig(configPath, config, &warnings);
		for (const auto& warning : warnings) {
			WARN("config: {}", warning);
		}

		if (!config.enabled) {
			INFO("enabled=0 ({}); no patch, no playback, no bridge", configPath.string());
			return;
		}

		g_muteGameMusic = config.muteGameMusic;
		g_enabled.store(true);

		// 各功能独立降级：一个失败不 return 掉其他功能。
		if (config.muteGameMusic) {
			if (!FmodControl::Install(config.busPaths)) {
				WARN("game music mute disabled; playback continues");
			}
		} else {
			INFO("mute_game_music=0; game music left untouched");
		}

		if (!Playback::Initialize(win64, config.volume)) {
			WARN("local playback unavailable; bridge control still active");
		}

		INFO("stage: auto-start bridge");
		if (config.autoStartBridge && g_module) {
			wchar_t modulePath[MAX_PATH]{};
			const auto length = ::GetModuleFileNameW(static_cast<HMODULE>(g_module), modulePath, MAX_PATH);
			if (length > 0) {
				try {
					BridgeLauncher::Options bridgeOptions;
					bridgeOptions.script = BridgeLauncher::ScriptPathFromModule(
						std::filesystem::path{ std::wstring{ modulePath, length } });
					bridgeOptions.python = config.bridgePython;
					bridgeOptions.host = config.bridgeHost;
					bridgeOptions.port = config.bridgePort;
					BridgeLauncher::Start(bridgeOptions);
				} catch (const std::exception& error) {
					WARN("auto-start bridge aborted: {}", error.what());
				} catch (...) {
					WARN("auto-start bridge aborted by unknown exception");
				}
			}
		}

		INFO("stage: companion panel");
		try {
			CompanionWindow::Options panel;
			panel.host = config.bridgeHost;
			panel.port = config.bridgeUiPort;
			panel.showOnStart = config.showPanelOnStart;
			panel.configPath = configPath.string();
			CompanionWindow::Start(panel);
		} catch (const std::exception& error) {
			WARN("companion panel aborted: {}", error.what());
		} catch (...) {
			WARN("companion panel aborted by unknown exception");
		}

		INFO("stage: lyric subtitle overlay");
		try {
			SubtitleOverlay::Options subtitle;
		subtitle.enabled = config.lyricSubtitle;
		subtitle.position = config.lyricSubtitlePosition;
		subtitle.color = config.lyricColor;
		subtitle.karaoke = config.lyricKaraoke;
			subtitle.gameRoot = gameRoot.string();
			SubtitleOverlay::Start(subtitle);
		} catch (const std::exception& error) {
			WARN("lyric subtitle aborted: {}", error.what());
		} catch (...) {
			WARN("lyric subtitle aborted by unknown exception");
		}

		INFO("stage: bridge client");
		try {
			BridgeClient::Options options;
			options.host = config.bridgeHost;
			options.port = config.bridgePort;
			options.hotkeys = config.hotkeys;
			options.onStatus = &OnStatus;
			g_client.Start(options);

			g_playbackStop.store(false);
			g_playbackThread = std::thread{ &PlaybackTickLoop };
			g_diagStop.store(false);
			g_diagThread = std::thread{ &DiagLoop };
		} catch (const std::exception& error) {
			WARN("bridge client aborted: {}", error.what());
		} catch (...) {
			WARN("bridge client aborted by unknown exception");
		}
		INFO("MusicPlayer installed (config {})", configPath.string());
	}

	void Shutdown()
	{
		g_diagStop.store(true);
		g_playbackStop.store(true);
		CompanionWindow::Stop();
		SubtitleOverlay::Stop();
		g_client.Stop();
		FmodControl::Shutdown();
		Playback::Shutdown();
		if (g_diagThread.joinable()) {
			g_diagThread.join();
		}
		if (g_playbackThread.joinable()) {
			g_playbackThread.join();
		}
		g_enabled.store(false);
	}

	void ShutdownDetach()
	{
		// DllMain(PROCESS_DETACH) 持 loader lock：只置标志 + detach，不 join / 不 IO。
		// 否则全局 std::thread 在静态析构时仍 joinable → std::terminate → 游戏闪退。
		g_diagStop.store(true);
		g_playbackStop.store(true);
		CompanionWindow::DetachOnExit();
		SubtitleOverlay::DetachOnExit();
		g_client.DetachOnExit();
		if (g_diagThread.joinable()) {
			g_diagThread.detach();
		}
		if (g_playbackThread.joinable()) {
			g_playbackThread.detach();
		}
		g_enabled.store(false);
	}
}
