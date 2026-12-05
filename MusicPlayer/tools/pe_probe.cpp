// 离线诊断：把真实 PE 按加载器布局映射进内存，验证 PeUtils 的 IAT 定位。
// 用法：pe_probe.exe <path-to-Darkest.exe>
#include "PeUtils.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

int wmain(int argc, wchar_t** argv)
{
	if (argc < 2) {
		std::printf("usage: pe_probe.exe <exe path>\n");
		return 2;
	}

	std::ifstream file{ argv[1], std::ios::binary };
	if (!file) {
		std::printf("cannot open exe\n");
		return 2;
	}
	const std::vector<std::uint8_t> disk{ std::istreambuf_iterator<char>{ file }, std::istreambuf_iterator<char>{} };
	const auto u16 = [&](std::size_t o) { return static_cast<std::uint16_t>(disk[o]) | (static_cast<std::uint16_t>(disk[o + 1]) << 8); };
	const auto u32 = [&](std::size_t o) {
		return static_cast<std::uint32_t>(disk[o]) | (static_cast<std::uint32_t>(disk[o + 1]) << 8) |
		       (static_cast<std::uint32_t>(disk[o + 2]) << 16) | (static_cast<std::uint32_t>(disk[o + 3]) << 24);
	};

	const auto pe = u32(0x3C);
	const auto sections = u16(pe + 6);
	const auto optionalSize = u16(pe + 4 + 16);
	const auto optional = pe + 4 + 20;
	const auto imageSize = u32(optional + 56);
	const auto headersSize = u32(optional + 60);
	std::printf("magic=%04X sections=%u image=0x%X headers=0x%X\n", u16(optional), sections, imageSize, headersSize);

	std::vector<std::uint8_t> image(imageSize, 0);
	const auto headerBytes = headersSize < disk.size() ? headersSize : disk.size();
	std::copy(disk.begin(), disk.begin() + headerBytes, image.begin());
	for (std::size_t i = 0; i < sections; ++i) {
		const auto o = pe + 4 + 20 + optionalSize + i * 40;
		const auto rawSize = u32(o + 16);
		const auto virtualAddress = u32(o + 12);
		const auto rawPointer = u32(o + 20);
		if (virtualAddress + rawSize <= image.size() && rawPointer + rawSize <= disk.size()) {
			std::copy(disk.begin() + rawPointer, disk.begin() + rawPointer + rawSize, image.begin() + virtualAddress);
		}
	}

	{
		auto rd32 = [&](std::size_t o) { std::uint32_t v{}; std::memcpy(&v, image.data() + o, 4); return v; };
		std::printf("image: e_lfanew=0x%X sig=0x%X magic=0x%X dir@+8=0x%X\n",
			rd32(0x3C), rd32(rd32(0x3C)), rd32(0x160), rd32(0x1D8));
	}
	std::printf("IMAGE_DIRECTORY_ENTRY_IMPORT=%d optional=0x%X magic=0x%X\n",
		IMAGE_DIRECTORY_ENTRY_IMPORT, static_cast<unsigned>(optional), u16(optional));
	std::printf("dirs+8=0x%X value=0x%X\n",
		static_cast<unsigned>(optional + 112 + 8), u32(optional + 112 + 8));
	const auto importRva = MusicPlayer::ImportDirectoryRva(image.data());
	std::printf("import dir RVA=0x%X\n", importRva);
	const auto slot = MusicPlayer::FindImportSlot(
		image.data(), "fmodstudio.dll", "?update@System@Studio@FMOD@@QEAA?AW4FMOD_RESULT@@XZ");
	if (!slot) {
		std::printf("FindImportSlot: NOT FOUND\n");
		return 1;
	}
	std::printf("FindImportSlot: RVA=0x%llX current=0x%llX\n",
		static_cast<unsigned long long>(slot->rva), static_cast<unsigned long long>(slot->current));
	return 0;
}
