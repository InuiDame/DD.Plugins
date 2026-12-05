#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace MusicPlayer::BridgeLauncher
{
	struct Options
	{
		std::filesystem::path script;   // <mod>/bridge/bridge.py
		std::string           python;   // 可为空：自动搜索 pythonw.exe / python.exe
		std::string           host = "127.0.0.1";
		std::uint16_t         port = 17321;
	};

	// 纯路径逻辑，供离线单测覆盖。
	std::filesystem::path ScriptPathFromModule(const std::filesystem::path& a_module);
	std::wstring BuildCommandLine(const std::wstring& a_python, const std::filesystem::path& a_script);

	// 返回 true 表示本次真的启动了进程；false 表示已有桥接或启动失败。
	bool Start(const Options& a_options);

	// 供 DllMain(DLL_PROCESS_DETACH) 使用：只做内核调用，不分配、不加锁、不 IO。
	void TerminateActiveOnDetach();

	// 供测试注入一个伪句柄，验证 detach 清理路径不会误关无效句柄。
	void SetActiveProcessForTest(std::uintptr_t a_handle);
	std::uintptr_t ActiveProcessForTest();
}
