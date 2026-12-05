#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace MusicPlayer
{
	// 在已加载的内存 PE 镜像里定位某个 DLL 的某个导入函数对应的 IAT 槽。
	// 所有地址都以 base + RVA 计算，绝不内嵌磁盘 VA。
	struct ImportSlot
	{
		std::uintptr_t  rva     = 0;  // IAT 槽相对模块基址的 RVA
		std::uintptr_t* address = nullptr;
		std::uintptr_t  current = 0;  // 发现时的原始值，用于全有或全无校验
	};

	std::optional<ImportSlot> FindImportSlot(
		const void*     a_moduleBase,
		std::string_view a_dllName,
		std::string_view a_importName);

	// 供离线测试构造合成 PE 使用；返回 DataDirectory[IMPORT] 的 RVA。
	std::uint32_t ImportDirectoryRva(const void* a_moduleBase);

	// 全有或全无校验的一部分：槽值必须等于 fmodstudio.dll 导出的真实地址。
	bool SlotMatches(const ImportSlot& a_slot, std::uintptr_t a_expected);

	// 大小写不敏感的 ASCII 比较（DLL 名与导入名都是 ASCII）。
	bool EqualsAsciiNoCase(std::string_view a_lhs, std::string_view a_rhs);
}
