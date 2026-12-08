#pragma once

namespace MusicPlayer::Hooks
{
	// DllMain 里只保存模块句柄（无 IO / 无分配）；Install 线程再用它定位随插件部署的 bridge/。
	void SetModule(void* a_module);

	// 由 DllMain 创建的独立线程调用；DllMain 本身不做任何重活。
	void Install();
	void Shutdown();

	// 仅由 DllMain(PROCESS_DETACH) 调用：置停止标志并 detach 所有全局线程，
	// 使它们在静态析构时不再 joinable（否则 std::thread 析构会 std::terminate）。
	// 不 join / 不分配 / 不 IO：loader lock 下任何阻塞都可能死锁。
	void ShutdownDetach();
}
