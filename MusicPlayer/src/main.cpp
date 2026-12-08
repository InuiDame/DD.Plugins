#include "BridgeLauncher.h"
#include "Hooks.h"
#include "PCH.h"

namespace
{
	std::once_flag g_once;

	void Initialize()
	{
		dku::Logger::Init(Plugin::NAME, std::to_string(Plugin::Version));
		INFO("game process: {}", dku::Hook::GetProcessName(::GetCurrentProcessId()));
		// 这是 DllMain 创建的后台线程：异常一旦逃逸就会 std::terminate 掉整个游戏。
		// 每个阶段单独兜底，失败只降级，绝不让游戏陪葬。
		try {
			MusicPlayer::Hooks::Install();
		} catch (const std::exception& error) {
			WARN("install aborted by exception: {}", error.what());
		} catch (...) {
			WARN("install aborted by unknown exception");
		}
	}
}

BOOL APIENTRY DllMain(HMODULE a_module, DWORD a_reason, LPVOID)
{
	if (a_reason == DLL_PROCESS_ATTACH) {
		::DisableThreadLibraryCalls(a_module);
		MusicPlayer::Hooks::SetModule(a_module);
		// DllMain 持加载器锁：只创建线程，不做 IO / alloc / hook。
		::CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
			try {
				std::call_once(g_once, &Initialize);
			} catch (const std::exception& error) {
				WARN("init thread aborted: {}", error.what());
			} catch (...) {
				WARN("init thread aborted by unknown exception");
			}
			return 0;
		}, nullptr, 0, nullptr);
	}
	if (a_reason == DLL_PROCESS_DETACH) {
		// 只做内核调用：置停止标志 + detach 全局线程（否则 std::thread joinable
		// 析构会 std::terminate），结束桥接进程；全程不 join / 不分配 / 不 IO。
		MusicPlayer::Hooks::ShutdownDetach();
		MusicPlayer::BridgeLauncher::TerminateActiveOnDetach();
	}
	return TRUE;
}
