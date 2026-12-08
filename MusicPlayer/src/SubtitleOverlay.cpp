#include "SubtitleOverlay.h"

#include "PCH.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace MusicPlayer::SubtitleOverlay
{
	namespace
	{
		constexpr wchar_t kClassName[] = L"MusicPlayerLyricSubtitle";
		constexpr UINT     kTimerRefresh = 1;
		constexpr UINT     kAppQuit = WM_APP + 1;

		Options                              g_options;
		std::thread                          g_thread;
		std::atomic<bool>                    g_stop{ false };
		std::atomic<bool>                    g_enabled{ true };
		std::mutex                           g_optionsLock;
		std::mutex                           g_textLock;
		std::string                          g_lyric;
		HWND                                 g_window = nullptr;
		HWND                                 g_gameWindow = nullptr;
		HFONT                                g_font = nullptr;
		HBRUSH                               g_fill = nullptr;
		COLORREF                             g_color = RGB(240, 232, 214);

		std::wstring Utf8ToWide(std::string_view a_text)
		{
			if (a_text.empty()) {
				return {};
			}
			const int length = ::MultiByteToWideChar(CP_UTF8, 0, a_text.data(),
				static_cast<int>(a_text.size()), nullptr, 0);
			if (length <= 0) {
				return {};
			}
			std::wstring result(static_cast<std::size_t>(length), L'\0');
			::MultiByteToWideChar(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()),
				result.data(), length);
			return result;
		}

		COLORREF ParseColor(std::string_view a_hex, COLORREF a_fallback)
		{
			if (a_hex.size() != 6) {
				return a_fallback;
			}
			unsigned int value = 0;
			for (const char ch : a_hex) {
				value <<= 4;
				if (ch >= '0' && ch <= '9') { value += static_cast<unsigned>(ch - '0'); }
				else if (ch >= 'a' && ch <= 'f') { value += static_cast<unsigned>(ch - 'a' + 10); }
				else if (ch >= 'A' && ch <= 'F') { value += static_cast<unsigned>(ch - 'A' + 10); }
				else { return a_fallback; }
			}
			return RGB(static_cast<int>((value >> 16) & 0xFF),
				static_cast<int>((value >> 8) & 0xFF),
				static_cast<int>(value & 0xFF));
		}

		struct WindowPick
		{
			HWND   handle = nullptr;
			std::uint64_t area = 0;
		};

		BOOL CALLBACK PickGameWindow(HWND a_window, LPARAM a_param)
		{
			if (!::IsWindowVisible(a_window) || ::IsIconic(a_window)) {
				return TRUE;
			}
			DWORD processId = 0;
			::GetWindowThreadProcessId(a_window, &processId);
			if (processId != ::GetCurrentProcessId()) {
				return TRUE;
			}
			wchar_t className[128]{};
			if (::GetClassNameW(a_window, className, 128) > 0 &&
				std::wstring_view{ className }.starts_with(L"MusicPlayer")) {
				return TRUE;
			}
			RECT rect{};
			if (!::GetWindowRect(a_window, &rect)) {
				return TRUE;
			}
			const auto width = static_cast<std::int64_t>(rect.right - rect.left);
			const auto height = static_cast<std::int64_t>(rect.bottom - rect.top);
			if (width < 320 || height < 240) {
				return TRUE;
			}
			auto* pick = reinterpret_cast<WindowPick*>(a_param);
			const auto area = static_cast<std::uint64_t>(width * height);
			if (area > pick->area) {
				pick->area = area;
				pick->handle = a_window;
			}
			return TRUE;
		}

		void Reposition()
		{
			if (!g_window) {
				return;
			}
			WindowPick pick;
			::EnumWindows(&PickGameWindow, reinterpret_cast<LPARAM>(&pick));
			g_gameWindow = pick.handle;
			if (!g_gameWindow) {
				return;
			}
			RECT rect{};
			if (!::GetWindowRect(g_gameWindow, &rect)) {
				return;
			}
			const int gameWidth = rect.right - rect.left;
			const int width = (std::min)(gameWidth - 80, 1000);
			if (width < 320) {
				return;
			}
			std::string position;
			{
				std::lock_guard<std::mutex> lock{ g_optionsLock };
				position = g_options.position;
			}
			const int height = 74;
			const int x = rect.left + (gameWidth - width) / 2;
			const int y = position == "bottom" ? rect.bottom - height - 34 : rect.top + 40;
			::SetWindowPos(g_window, HWND_TOPMOST, x, y, width, height,
				SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		}

		void Paint(HWND a_window)
		{
			PAINTSTRUCT paint{};
			HDC dc = ::BeginPaint(a_window, &paint);
			if (!dc) {
				return;
			}
			RECT rect{};
			::GetClientRect(a_window, &rect);

			// 纯文字字幕：黑色作为透明色键，背景与边框完全不可见。
			::FillRect(dc, &rect, g_fill ? g_fill : reinterpret_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));

			std::string text;
			{
				std::lock_guard<std::mutex> lock{ g_textLock };
				text = g_lyric;
			}
			COLORREF color = RGB(240, 232, 214);
			{
				std::lock_guard<std::mutex> lock{ g_optionsLock };
				color = g_color;
			}
			const auto wide = Utf8ToWide(text);
			if (!wide.empty()) {
				::SetBkMode(dc, TRANSPARENT);
				if (g_font) {
					::SelectObject(dc, g_font);
				}
				RECT content = rect;
				::InflateRect(&content, -18, -6);

				// 第一行是原文，第二行是中文翻译。
				std::vector<std::wstring> lines;
				std::size_t start = 0;
				while (true) {
					const auto pos = wide.find(L'\n', start);
					lines.push_back(wide.substr(start, pos == std::wstring::npos
						? std::wstring::npos : pos - start));
					if (pos == std::wstring::npos || lines.size() >= 2) {
						break;
					}
					start = pos + 1;
				}
				const int totalHeight = content.bottom - content.top;
				const int each = lines.size() >= 2 ? totalHeight / 2 : totalHeight;
				for (std::size_t i = 0; i < lines.size(); ++i) {
					RECT row{ content.left, content.top + static_cast<int>(i) * each,
						content.right, content.top + static_cast<int>(i + 1) * each };
					::SetTextColor(dc, color);
					::DrawTextW(dc, lines[i].c_str(), static_cast<int>(lines[i].size()), &row,
						DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP | DT_END_ELLIPSIS);
				}
			}
			::EndPaint(a_window, &paint);
		}

		LRESULT CALLBACK WindowProc(HWND a_window, UINT a_message, WPARAM a_wparam, LPARAM a_lparam)
		{
			try {
				switch (a_message) {
				case WM_PAINT:
					Paint(a_window);
					return 0;
				case WM_ERASEBKGND:
					return 1;
				case WM_TIMER:
					if (a_wparam == kTimerRefresh) {
						Reposition();
						std::string visible;
						{
							std::lock_guard<std::mutex> lock{ g_textLock };
							visible = g_lyric;
						}
						const bool show = g_enabled.load() && !visible.empty();
						::ShowWindow(a_window, show ? SW_SHOWNOACTIVATE : SW_HIDE);
						::InvalidateRect(a_window, nullptr, FALSE);
					}
					return 0;
				case kAppQuit:
					::DestroyWindow(a_window);
					return 0;
				case WM_DESTROY:
					::KillTimer(a_window, kTimerRefresh);
					return 0;
				default:
					return ::DefWindowProcW(a_window, a_message, a_wparam, a_lparam);
				}
			} catch (...) {
				return 0; // 异常绝不能穿过 Windows 消息边界
			}
		}

		void Run()
		{
			try {
				WNDCLASSW windowClass{};
				windowClass.lpfnWndProc = &WindowProc;
				windowClass.hInstance = ::GetModuleHandleW(nullptr); // 与 CreateWindowEx 必须一致
				windowClass.lpszClassName = kClassName;
				windowClass.hbrBackground = nullptr;
				::RegisterClassW(&windowClass);

				g_font = ::CreateFontW(-26, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
					DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
					ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei");
				g_fill = ::CreateSolidBrush(RGB(0, 0, 0));

				g_window = ::CreateWindowExW(
					WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
					kClassName, L"MusicPlayer Lyric", WS_POPUP,
					0, 0, 800, 74, nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
				if (!g_window) {
					WARN("lyric subtitle window creation failed: {}", ::GetLastError());
					return;
				}
				::SetLayeredWindowAttributes(g_window, RGB(0, 0, 0), 255, LWA_COLORKEY);
				Reposition();
				::SetTimer(g_window, kTimerRefresh, 200, nullptr);

				MSG message{};
				while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
					::TranslateMessage(&message);
					::DispatchMessageW(&message);
					if (!g_stop.load()) {
						continue;
					}
					if (message.message == kAppQuit) {
						break;
					}
				}
			} catch (const std::exception& error) {
				WARN("lyric subtitle thread aborted: {}", error.what());
			} catch (...) {
				WARN("lyric subtitle thread aborted by unknown exception");
			}
			if (g_window) {
				::DestroyWindow(g_window);
				g_window = nullptr;
			}
			if (g_font) { ::DeleteObject(g_font); g_font = nullptr; }
			if (g_fill) { ::DeleteObject(g_fill); g_fill = nullptr; }
		}
	}

	void Start(const Options& a_options)
	{
		// 线程始终启动，设置面板才能即时开关字幕；enabled 只决定当前是否显示。
		g_options = a_options;
		{
			std::lock_guard<std::mutex> lock{ g_optionsLock };
			g_color = ParseColor(g_options.color, RGB(240, 232, 214));
		}
		g_enabled.store(a_options.enabled);
		g_stop.store(false);
		try {
			g_thread = std::thread{ &Run };
		} catch (const std::exception& error) {
			WARN("lyric subtitle thread start failed: {}", error.what());
		}
	}

	void Stop()
	{
		if (!g_thread.joinable()) {
			return;
		}
		g_stop.store(true);
		if (g_window) {
			::PostMessageW(g_window, kAppQuit, 0, 0);
		} else {
			::PostThreadMessageW(::GetThreadId(g_thread.native_handle()), WM_QUIT, 0, 0);
		}
		if (g_thread.joinable()) {
			g_thread.join();
		}
	}

	void DetachOnExit()
	{
		g_stop.store(true);
		if (g_window) {
			::PostMessageW(g_window, kAppQuit, 0, 0);
		}
		// 不 join：loader lock 下 join 会死锁。detach 后线程靠 g_stop 与消息循环自行退出。
		if (g_thread.joinable()) {
			g_thread.detach();
		}
		g_window = nullptr;
	}

	void SetLyric(std::string_view a_utf8)
	{
		std::lock_guard<std::mutex> lock{ g_textLock };
		if (g_lyric == a_utf8) {
			return;
		}
		g_lyric = std::string{ a_utf8 };
	}

	// 错误提示已移至播放器面板，字幕层只显示歌词；保留符号兼容，调用为空操作。
	void SetError(std::string_view)
	{
	}

	void SetEnabled(bool a_enabled)
	{
		g_enabled.store(a_enabled);
	}

	void SetPosition(std::string_view a_position)
	{
		if (a_position != "top" && a_position != "bottom") {
			return;
		}
		std::lock_guard<std::mutex> lock{ g_optionsLock };
		g_options.position = std::string{ a_position };
	}

	void SetColor(std::string_view a_hex)
	{
		std::lock_guard<std::mutex> lock{ g_optionsLock };
		g_color = ParseColor(a_hex, RGB(240, 232, 214));
	}

}
