#pragma once

namespace MusicPlayer::Hooks
{
	// DllMain 里只保存模块句柄（无 IO / 无分配）；Install 线程再用它定位随插件部署的 bridge/。
	void SetModule(void* a_module);

	// 由 DllMain 创建的独立线程调用；DllMain 本身不做任何重活。
	void Install();
	void Shutdown();
}
