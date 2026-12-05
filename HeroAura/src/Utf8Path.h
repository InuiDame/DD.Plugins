#pragma once

// Windows 下 std::filesystem::path::string() 走系统 ACP（代码页）。
// 玩家路径只要含一个 ACP 无法表示的字符（中文用户名、中文安装目录等），
// 就会抛 filesystem_error: "No mapping for the Unicode character exists
// in the target multi-byte code page."，整个规则扫描随之中断。
// 路径比较一律用宽字符，需要窄字符串时统一转 UTF-8，不依赖系统代码页。

#include <cstddef>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

#include <windows.h>

namespace DdPath {

inline std::string ToUtf8(std::wstring_view wide)
{
    if (wide.empty()) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(),
        static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
        out.data(), n, nullptr, nullptr);
    return out;
}

inline std::string Utf8(const std::filesystem::path& p)
{
    const auto u8 = p.u8string();  // MSVC 按 UTF-8 编码，不经过 ACP
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

inline bool EqualsNoCaseWide(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(static_cast<wint_t>(a[i])) !=
            std::towlower(static_cast<wint_t>(b[i]))) {
            return false;
        }
    }
    return true;
}

inline bool EndsWithNoCaseWide(std::wstring_view text, std::wstring_view suffix)
{
    return suffix.size() <= text.size() &&
           EqualsNoCaseWide(text.substr(text.size() - suffix.size()), suffix);
}

}  // namespace DdPath
