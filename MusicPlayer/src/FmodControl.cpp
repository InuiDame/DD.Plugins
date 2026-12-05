#include "FmodControl.h"

#include "Config.h"
#include "PeUtils.h"
#include "PCH.h"

namespace MusicPlayer::FmodControl
{
	namespace
	{
		constexpr std::string_view kStudioUpdateName = "?update@System@Studio@FMOD@@QEAA?AW4FMOD_RESULT@@XZ"sv;
		constexpr std::string_view kStudioGetCoreName =
			"?getCoreSystem@System@Studio@FMOD@@QEBA?AW4FMOD_RESULT@@PEAPEAV13@@Z"sv;
		constexpr std::string_view kStudioDll = "fmodstudio.dll"sv;

		using FnUpdate = int (__fastcall*)(void*);
		using FnGetBus = int (__fastcall*)(void*, const char*, void**);
		using FnSetMute = int (__fastcall*)(void*, int);
		using FnGetCore = int (__fastcall*)(void*, void**);

		std::atomic<void*> g_system{ nullptr };
		std::atomic<bool>  g_muteRequested{ false };
		std::atomic<bool>  g_busMuted{ false };
		std::atomic<void*> g_bus{ nullptr };
		// 首次解析时 bank 可能尚未加载；失败后按 hook 调用数定期重试，而不是一次性锁死。
		std::atomic<std::uint64_t> g_busRetryAt{ 0 };
		constexpr std::uint64_t    kBusRetryCalls = 120; // 约 2 秒 @60fps

		std::atomic<std::uint64_t> g_hookCalls{ 0 };
		std::atomic<std::uint64_t> g_busFound{ 0 };
		std::atomic<std::uint64_t> g_muteChanges{ 0 };
		std::atomic<std::uint64_t> g_failures{ 0 };

		std::vector<std::string> g_busPaths;
		std::uintptr_t*          g_slot = nullptr;
		std::uintptr_t           g_original = 0;
		DWORD                    g_oldProtect = 0;
		FnGetBus                 g_getBus = nullptr;
		FnSetMute                g_setMute = nullptr;
		FnGetCore                g_getCore = nullptr;
		std::atomic<void*>       g_core{ nullptr };
		std::atomic<std::uint32_t> g_warnCount{ 0 };

		void WarnOnceOrFew(std::string_view a_message)
		{
			if (const auto n = ++g_warnCount; n <= 8) {
				WARN("{} (warn #{})", std::string{ a_message }, n);
			}
		}

		void ApplyMuteOnAudioThread()
		{
			const bool desired = g_muteRequested.load(std::memory_order_relaxed);
			if (desired == g_busMuted.load(std::memory_order_relaxed)) {
				return;
			}

			void* system = g_system.load(std::memory_order_relaxed);
			if (!system || !g_getBus || !g_setMute) {
				return;
			}

			void* bus = g_bus.load(std::memory_order_relaxed);
			if (!bus && g_hookCalls.load(std::memory_order_relaxed) >= g_busRetryAt.load(std::memory_order_relaxed)) {
				g_busRetryAt.store(g_hookCalls.load(std::memory_order_relaxed) + kBusRetryCalls,
					std::memory_order_relaxed);
				for (const auto& path : g_busPaths) {
					void* candidate = nullptr;
					if (g_getBus(system, path.c_str(), &candidate) == 0 && candidate) {
						bus = candidate;
						g_bus.store(bus, std::memory_order_relaxed);
						++g_busFound;
						INFO("FMOD Studio music bus resolved: {}", path);
						break;
					}
				}
				if (!bus) {
					WarnOnceOrFew("no music bus matched; game music will not be muted");
				}
			}

			if (!bus) {
				return;
			}

			if (g_setMute(bus, desired ? 1 : 0) == 0) {
				g_busMuted.store(desired, std::memory_order_relaxed);
				++g_muteChanges;
				INFO("game music bus {}", desired ? "muted" : "restored");
			} else {
				++g_failures;
				WarnOnceOrFew("FMOD_Studio_Bus_SetMute failed");
			}
		}

		int __fastcall HookedStudioUpdate(void* a_system)
		{
			++g_hookCalls; // 无条件计数：用来区分“没被调用”和“调用了但判断错”
			if (a_system) {
				g_system.store(a_system, std::memory_order_relaxed);
			}
			ApplyMuteOnAudioThread();
			return reinterpret_cast<FnUpdate>(g_original)(a_system);
		}
	}

	bool Install(std::string_view a_busPathsCsv)
	{
		g_busPaths = SplitPaths(a_busPathsCsv);
		if (g_busPaths.empty()) {
			WARN("music_bus_paths is empty; NOT patching");
			return false;
		}

		const auto studio = ::GetModuleHandleW(L"fmodstudio.dll");
		if (!studio) {
			WARN("fmodstudio.dll not loaded; NOT patching");
			return false;
		}

		const auto expected = ::GetProcAddress(studio, kStudioUpdateName.data());
		if (!expected) {
			WARN("FMOD Studio update export not found; NOT patching");
			return false;
		}

		const auto mainModule = ::GetModuleHandleW(nullptr);
		const auto slot = FindImportSlot(mainModule, kStudioDll, kStudioUpdateName);
		if (!slot) {
			WARN("FMOD Studio update IAT slot not found; NOT patching");
			return false;
		}
		if (!SlotMatches(*slot, reinterpret_cast<std::uintptr_t>(expected))) {
			WARN("FMOD Studio update IAT slot mismatch (slot={:X}, expected={:X}, RVA={:X}); NOT patching",
				slot->current, reinterpret_cast<std::uintptr_t>(expected), slot->rva);
			return false;
		}

		const auto getBus = ::GetProcAddress(studio, "FMOD_Studio_System_GetBus");
		const auto setMute = ::GetProcAddress(studio, "FMOD_Studio_Bus_SetMute");
		const auto getCore = ::GetProcAddress(studio, kStudioGetCoreName.data());
		if (!getBus || !setMute || !getCore) {
			WARN("FMOD Studio bus/core API missing; NOT patching");
			return false;
		}

		DWORD oldProtect = 0;
		if (!::VirtualProtect(slot->address, sizeof(std::uintptr_t), PAGE_READWRITE, &oldProtect)) {
			WARN("VirtualProtect failed; NOT patching");
			return false;
		}

		// 到这里所有校验都过了，才写唯一一处字节。
		g_slot = slot->address;
		g_original = slot->current;
		g_oldProtect = oldProtect;
		g_getBus = reinterpret_cast<FnGetBus>(getBus);
		g_setMute = reinterpret_cast<FnSetMute>(setMute);
		g_getCore = reinterpret_cast<FnGetCore>(getCore);
		*slot->address = reinterpret_cast<std::uintptr_t>(&HookedStudioUpdate);
		::FlushInstructionCache(::GetCurrentProcess(), slot->address, sizeof(std::uintptr_t));

		INFO("IAT hook installed at base+RVA {:X}", slot->rva);
		return true;
	}

	void* GetCoreSystem()
	{
		if (const auto cached = g_core.load(std::memory_order_relaxed)) {
			return cached;
		}
		const auto studio = g_system.load(std::memory_order_relaxed);
		if (!studio || !g_getCore) {
			return nullptr;
		}
		void* core = nullptr;
		if (g_getCore(studio, &core) != 0 || !core) {
			return nullptr;
		}
		g_core.store(core, std::memory_order_relaxed);
		return core;
	}

	void SetMuteRequested(bool a_value)
	{
		g_muteRequested.store(a_value, std::memory_order_relaxed);
	}

	void Shutdown()
	{
		g_muteRequested.store(false, std::memory_order_relaxed);
		g_busMuted.store(false, std::memory_order_relaxed);

		if (g_slot) {
			DWORD protect = 0;
			if (::VirtualProtect(g_slot, sizeof(std::uintptr_t), PAGE_READWRITE, &protect)) {
				*g_slot = g_original;
				::FlushInstructionCache(::GetCurrentProcess(), g_slot, sizeof(std::uintptr_t));
				::VirtualProtect(g_slot, sizeof(std::uintptr_t), protect, &protect);
				INFO("IAT hook restored at base+RVA {:X}",
					reinterpret_cast<std::uintptr_t>(g_slot) - reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr)));
			}
			g_slot = nullptr;
		}
	}

	Stats GetStats()
	{
		return Stats{
			g_hookCalls.load(std::memory_order_relaxed),
			g_busFound.load(std::memory_order_relaxed),
			g_muteChanges.load(std::memory_order_relaxed),
			g_failures.load(std::memory_order_relaxed),
		};
	}
}
