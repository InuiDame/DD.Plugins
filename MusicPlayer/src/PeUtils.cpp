#include "PeUtils.h"

#include <windows.h>

#include <cctype>
#include <cstring>

namespace MusicPlayer
{
	namespace
	{
		template <typename T>
		T ReadAt(const std::uint8_t* a_base, std::uintptr_t a_rva)
		{
			T value{};
			std::memcpy(&value, a_base + a_rva, sizeof(T));
			return value;
		}

		std::string_view ReadAscii(const std::uint8_t* a_base, std::uintptr_t a_rva)
		{
			const auto* begin = reinterpret_cast<const char*>(a_base + a_rva);
			return { begin, std::strlen(begin) };
		}
	}

	bool SlotMatches(const ImportSlot& a_slot, std::uintptr_t a_expected)
	{
		return a_slot.address != nullptr && a_slot.current == a_expected;
	}

	bool EqualsAsciiNoCase(std::string_view a_lhs, std::string_view a_rhs)
	{
		if (a_lhs.size() != a_rhs.size()) {
			return false;
		}
		for (std::size_t i = 0; i < a_lhs.size(); ++i) {
			const auto l = static_cast<unsigned char>(a_lhs[i]);
			const auto r = static_cast<unsigned char>(a_rhs[i]);
			if (::tolower(l) != ::tolower(r)) {
				return false;
			}
		}
		return true;
	}

	std::uint32_t ImportDirectoryRva(const void* a_moduleBase)
	{
		const auto* base = static_cast<const std::uint8_t*>(a_moduleBase);
		if (!base) {
			return 0;
		}

		const auto e_lfanew = ReadAt<std::uint32_t>(base, 0x3C);
		if (ReadAt<std::uint32_t>(base, e_lfanew) != 0x00004550U) { // "PE\0\0"
			return 0;
		}

		const auto  coff = e_lfanew + 4U;
		const auto  optionalSize = ReadAt<std::uint16_t>(base, coff + 16U);
		const auto  optional = coff + 20U;
		const auto  magic = ReadAt<std::uint16_t>(base, optional);
		std::uint32_t directories = optional + (magic == 0x20BU ? 112U : 96U);

		// Magic 是 2 字节；后面紧跟 Major/MinorLinkerVersion。
		// 早期实现误读 4 字节，真实 PE 会读成 0x330E020B 而永远返回 0。
		if (magic != 0x20BU) {
			return 0; // 只支持 x64
		}

		return ReadAt<std::uint32_t>(base, directories + 8U * IMAGE_DIRECTORY_ENTRY_IMPORT);
	}

	std::optional<ImportSlot> FindImportSlot(
		const void*     a_moduleBase,
		std::string_view a_dllName,
		std::string_view a_importName)
	{
		const auto* base = static_cast<const std::uint8_t*>(a_moduleBase);
		const auto  importRva = ImportDirectoryRva(base);
		if (!importRva) {
			return std::nullopt;
		}

		for (auto descriptorRva = importRva;; descriptorRva += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
			const auto descriptor = ReadAt<IMAGE_IMPORT_DESCRIPTOR>(base, descriptorRva);
			if (!descriptor.Name && !descriptor.FirstThunk && !descriptor.OriginalFirstThunk) {
				break;
			}
			if (!descriptor.Name || descriptor.FirstThunk == 0) {
				continue;
			}
			if (!EqualsAsciiNoCase(ReadAscii(base, descriptor.Name), a_dllName)) {
				continue;
			}

			const auto lookupRva = descriptor.OriginalFirstThunk != 0 ? descriptor.OriginalFirstThunk : descriptor.FirstThunk;
			for (std::uint32_t index = 0;; ++index) {
				const auto thunk = ReadAt<std::uint64_t>(base, lookupRva + static_cast<std::uint64_t>(index) * 8U);
				if (thunk == 0) {
					break;
				}
				if (thunk & (1ULL << 63)) {
					continue; // ordinal 导入，按名字匹配时跳过
				}

				const auto nameRva = static_cast<std::uint32_t>(thunk);
				if (!EqualsAsciiNoCase(ReadAscii(base, nameRva + 2U), a_importName)) {
					continue;
				}

				const auto slotRva = descriptor.FirstThunk + static_cast<std::uint64_t>(index) * 8U;
				auto*      slot = reinterpret_cast<std::uintptr_t*>(const_cast<std::uint8_t*>(base) + slotRva);
				return ImportSlot{ slotRva, slot, *slot };
			}
		}

		return std::nullopt;
	}
}
