#include "Playback.h"

#include "FmodControl.h"
#include "PCH.h"

namespace MusicPlayer::Playback
{
	namespace
	{
		// FMOD_MODE: FMOD_LOOP_NORMAL(0x2) | FMOD_2D(0x8) | FMOD_CREATESTREAM(0x80)
		constexpr unsigned kStreamMode = 0x0000008AU;

		// FMOD 2.x: FMOD_System_Create(FMOD_SYSTEM**, unsigned int headerVersion)
		// 第二参数是头文件版本号（FMOD_VERSION），不是 headless；传错会得到 result=20。
		using FnSystemCreate      = int (__fastcall*)(void**, unsigned int);
		constexpr unsigned kFmodHeaderVersion = 0x0002030EU; // 实测 fmod.dll 2.3.14 (build 164239)
		using FnSystemInit        = int (__fastcall*)(void*, int, unsigned, void*);
		using FnSystemCreateStream= int (__fastcall*)(void*, const char*, unsigned, void*, void**);
		using FnSystemPlaySound   = int (__fastcall*)(void*, void*, void*, int, void**);
		using FnSystemUpdate      = int (__fastcall*)(void*);
		using FnSystemClose       = int (__fastcall*)(void*);
		using FnSystemRelease     = int (__fastcall*)(void*);
		using FnSoundRelease      = int (__fastcall*)(void*);
		using FnChannelStop       = int (__fastcall*)(void*);
		using FnChannelSetVolume  = int (__fastcall*)(void*, float);
		using FnChannelSetPaused  = int (__fastcall*)(void*, int);
		using FnChannelIsPlaying  = int (__fastcall*)(void*, int*);
		using FnChannelGetPosition= int (__fastcall*)(void*, unsigned int*, unsigned int);

		HMODULE           g_fmod = nullptr;
		void*             g_system = nullptr;
		void*             g_sound = nullptr;
		void*             g_channel = nullptr;
		float             g_volume = 0.85f;
		std::uint64_t     g_plays = 0;
		std::uint64_t     g_failures = 0;
		std::uint64_t     g_initializes = 0;
		std::atomic<bool> g_ready{ false };
		bool              g_borrowed = false;  // 使用游戏自己的 low-level System，不 Close/Release

		// FMOD low-level System 以 flags=0 初始化，未启用 FMOD_INIT_THREADSAFE，跨线程调用必须串行化。
		// OnStatus（桥接客户端线程）切歌会 Stop/Release/Play，PlaybackTickLoop（独立线程）同时
		// Update/GetPositionMs；若并发访问同一 g_system/g_channel，会 use-after-free 导致游戏闪退。
		// 所有公开 API 共用这把锁；内部 helper（EnsureSystem/ReleaseCurrentSound/Bind）由调用方持锁。
		std::mutex g_fmodMutex;

		FnSystemCreate       f_create = nullptr;
		FnSystemInit         f_init = nullptr;
		FnSystemCreateStream f_stream = nullptr;
		FnSystemPlaySound    f_play = nullptr;
		FnSystemUpdate       f_update = nullptr;
		FnSystemClose        f_close = nullptr;
		FnSystemRelease      f_release = nullptr;
		FnSoundRelease       f_soundRelease = nullptr;
		FnChannelStop        f_stop = nullptr;
		FnChannelSetVolume   f_setVolume = nullptr;
		FnChannelSetPaused   f_setPaused = nullptr;
		FnChannelIsPlaying   f_isPlaying = nullptr;
		FnChannelGetPosition f_getPosition = nullptr;

		template <typename Fn>
		bool Bind(Fn& a_target, HMODULE a_module, const char* a_name)
		{
			a_target = reinterpret_cast<Fn>(::GetProcAddress(a_module, a_name));
			if (!a_target) {
				WARN("fmod.dll missing export: {}", a_name);
				return false;
			}
			return true;
		}

		void ReleaseCurrentSound()
		{
			if (g_channel && f_stop) {
				f_stop(g_channel);
				g_channel = nullptr;
			}
			if (g_sound && f_soundRelease) {
				f_soundRelease(g_sound);
				g_sound = nullptr;
			}
		}
	}

	bool Initialize(const std::filesystem::path& a_gameWin64Dir, float a_volume)
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		g_volume = a_volume;
		const auto dll = a_gameWin64Dir / "fmod.dll";

		g_fmod = ::LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (!g_fmod) {
			WARN("cannot load {}", dll.string());
			++g_failures;
			return false;
		}

		bool ok = true;
		ok &= Bind(f_create, g_fmod, "FMOD_System_Create");
		ok &= Bind(f_init, g_fmod, "FMOD_System_Init");
		ok &= Bind(f_stream, g_fmod, "FMOD_System_CreateStream");
		ok &= Bind(f_play, g_fmod, "FMOD_System_PlaySound");
		ok &= Bind(f_update, g_fmod, "FMOD_System_Update");
		ok &= Bind(f_close, g_fmod, "FMOD_System_Close");
		ok &= Bind(f_release, g_fmod, "FMOD_System_Release");
		ok &= Bind(f_soundRelease, g_fmod, "FMOD_Sound_Release");
		ok &= Bind(f_stop, g_fmod, "FMOD_Channel_Stop");
		ok &= Bind(f_setVolume, g_fmod, "FMOD_Channel_SetVolume");
		ok &= Bind(f_setPaused, g_fmod, "FMOD_Channel_SetPaused");
		ok &= Bind(f_isPlaying, g_fmod, "FMOD_Channel_IsPlaying");
		// 位置查询只用于歌词同步，缺失时降级为无歌词，不影响播放。
		f_getPosition = reinterpret_cast<FnChannelGetPosition>(::GetProcAddress(g_fmod, "FMOD_Channel_GetPosition"));
		if (!ok) {
			++g_failures;
			return false;
		}

		++g_initializes;
		g_ready.store(true);
		INFO("FMOD low-level bindings ready from {}; system acquired on first play", dll.string());
		return true;
	}

	// 优先复用游戏 Studio System 的底层 System（已初始化、无设备冲突）；
	// hook 不可用时退回独立 System。两条路径都记录 FMOD 原始错误码。
	bool EnsureSystem()
	{
		if (g_system) {
			return true;
		}
		if (!g_ready.load()) {
			return false;
		}

		// 优先独立 System：已离线端到端验证过 create/init/stream/play，
		// 且与游戏 System 共存实测无冲突。借用游戏 core 只作为兜底。
		void* system = nullptr;
		const auto createResult = f_create(&system, kFmodHeaderVersion);
		if (createResult == 0 && system) {
			const auto initResult = f_init(system, 32, 0, nullptr); // FMOD_INIT_NORMAL
			if (initResult == 0) {
				g_system = system;
				g_borrowed = false;
				INFO("independent FMOD system ready (header version 0x2030E)");
				return true;
			}
			WARN("FMOD_System_Init failed (result={}); trying game core", initResult);
			f_release(system);
			system = nullptr;
		} else {
			WARN("FMOD_System_Create failed (result={}); trying game core", createResult);
		}

		if (void* core = FmodControl::GetCoreSystem()) {
			g_system = core;
			g_borrowed = true;
			INFO("using game FMOD core system (fallback)");
			return true;
		}
		++g_failures;
		return false;
	}

	bool Play(std::string_view a_pathUtf8)
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		if (!g_ready.load() || !f_stream || !f_play || !EnsureSystem()) {
			return false;
		}
		ReleaseCurrentSound();

		const std::string path{ a_pathUtf8 };
		void*             sound = nullptr;
		const auto        result = f_stream(g_system, path.c_str(), kStreamMode, nullptr, &sound);
		if (result != 0 || !sound) {
			WARN("FMOD_System_CreateStream failed ({}) for {}", result, path);
			++g_failures;
			return false;
		}

		void* channel = nullptr;
		if (f_play(g_system, sound, nullptr, 0, &channel) != 0) {
			WARN("FMOD_System_PlaySound failed for {}", path);
			f_soundRelease(sound);
			++g_failures;
			return false;
		}

		g_sound = sound;
		g_channel = channel;
		if (f_setVolume && channel) {
			f_setVolume(channel, g_volume);
		}
		++g_plays;
		INFO("playing {}", path);
		return true;
	}

	void Pause(bool a_value)
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		if (g_channel && f_setPaused) {
			f_setPaused(g_channel, a_value ? 1 : 0);
		}
	}

	void Stop()
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		ReleaseCurrentSound();
	}

	void SetVolume(float a_volume)
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		g_volume = a_volume;
		if (g_channel && f_setVolume) {
			f_setVolume(g_channel, g_volume);
		}
	}

	void Update()
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		// 借用游戏 System 时，游戏自己的 Studio::update 每帧已更新 core，不重复更新。
		if (!g_borrowed && g_ready.load() && g_system && f_update) {
			f_update(g_system);
		}
	}

	void Shutdown()
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		g_ready.store(false);
		ReleaseCurrentSound();
		if (!g_borrowed && g_system) {
			if (f_close) {
				f_close(g_system);
			}
			if (f_release) {
				f_release(g_system);
			}
		}
		g_system = nullptr;
		g_borrowed = false;
	}

	std::uint64_t GetPositionMs()
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		if (!g_channel || !f_getPosition) {
			return 0;
		}
		unsigned int position = 0;
		// FMOD_TIMEUNIT_MS = 0x1
		if (f_getPosition(g_channel, &position, 0x00000001U) != 0) {
			return 0;
		}
		return position;
	}

	Stats GetStats()
	{
		std::lock_guard<std::mutex> lock{ g_fmodMutex };
		return Stats{ g_initializes, g_plays, g_failures, g_ready.load() };
	}
}
