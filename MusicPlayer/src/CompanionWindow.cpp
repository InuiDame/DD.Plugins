#include "CompanionWindow.h"

#include "Config.h"
#include "PCH.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <winhttp.h>
#include <windowsx.h>

#include <algorithm>
#include <iterator>

#include <nlohmann/json.hpp>

namespace MusicPlayer::CompanionWindow
{
	namespace
	{
		using json = nlohmann::json;

		constexpr wchar_t kClassName[] = L"MusicPlayerCompanionGlass";
		constexpr UINT     kTimerRefresh = 1;
		constexpr UINT     kTimerHotkeyPoll = 2;
		constexpr UINT     kTimerAlign = 3;
		constexpr int      kHotkeyToggle = 1;
		constexpr UINT     kAppQuit = WM_APP + 1;

		// 多层收纳布局：主层=播放/搜索/列表，账户层=登录等低频操作（可折叠）。
		// 顶部预留独立的「正在播放」与「提示」两行，避免会员提示被单行静态控件裁掉。
		constexpr int  kWindowWidth = 620;
		constexpr int  kWindowHeight = 760;
		constexpr int  kHeaderHeight = 44;
		constexpr int  kListX = 16;
		constexpr int  kListY = 206;
		constexpr int  kListW = 588;
		constexpr int  kListHCollapsed = 430;
		constexpr int  kListHExpanded = 370;
		constexpr int  kAccountRowY = 646;
		constexpr int  kLoginStatusY = 682;
		constexpr int  kSettingsY = 206;
		constexpr BYTE kWindowAlpha = 236;

		// 半透明深色玻璃配色；整体再叠一层窗口级 alpha。
		constexpr COLORREF kBackground = RGB(14, 15, 19);
		constexpr COLORREF kPanel = RGB(25, 27, 34);
		constexpr COLORREF kButton = RGB(37, 40, 49);
		constexpr COLORREF kButtonHover = RGB(53, 57, 69);
		constexpr COLORREF kButtonPressed = RGB(75, 81, 96);
		constexpr COLORREF kBorder = RGB(64, 68, 81);
		constexpr COLORREF kText = RGB(234, 236, 242);
		constexpr COLORREF kSubText = RGB(158, 164, 178);
		constexpr COLORREF kAccent = RGB(88, 150, 220);
		constexpr COLORREF kVipGold = RGB(232, 190, 96);

		// 主层控件
		constexpr int kIdSource = 100;
		constexpr int kIdQuery = 101;
		constexpr int kIdSearch = 102;
		constexpr int kIdAll = 103;
		constexpr int kIdFavorites = 104;
		constexpr int kIdList = 105;
		constexpr int kIdPrev = 106;
		constexpr int kIdToggle = 107;
		constexpr int kIdNext = 108;
		constexpr int kIdStop = 109;
		constexpr int kIdFavorite = 110;
		constexpr int kIdVolDown = 111;
		constexpr int kIdVolUp = 112;
		constexpr int kIdVolumeText = 123;
		constexpr int kIdHint = 124;
		constexpr int kIdStatus = 116;
		constexpr int kIdHide = 115;
		constexpr int kIdVolumeBar = 125;
		constexpr int kIdMode = 126;
		// 设置层
		constexpr int kIdSettingsButton = 130;
		constexpr int kIdSetMute = 131;
		constexpr int kIdSetLyric = 132;
		constexpr int kIdSetPanel = 133;
		constexpr int kIdSetAutoBridge = 134;
		constexpr int kIdSetPosition = 135;
		constexpr int kIdSetNetease = 136;
		constexpr int kIdSetQQ = 137;
		constexpr int kIdSetSpotify = 138;
		constexpr int kIdSetApple = 139;
		constexpr int kIdSetLibrary = 140;
		constexpr int kIdSaveSettings = 141;
		constexpr int kIdSetTranslation = 142;
		constexpr int kIdSetKaraoke = 143;
		constexpr int kIdSetColor = 144;
		// 账户层（可折叠）
		constexpr int kIdAccounts = 121;
		constexpr int kIdVip = 122;
		constexpr int kIdLoginNetease = 113;
		constexpr int kIdLoginQQ = 114;
		constexpr int kIdLoginSpotify = 118;
		constexpr int kIdOpenPlayer = 119;
		constexpr int kIdLoginStatus = 117;
		constexpr int kIdQQFavorites = 120;

		Options                   g_options;
		std::thread               g_thread;
		std::atomic<bool>         g_stop{ false };
		std::atomic<bool>         g_running{ false };
		HWND                      g_window = nullptr;
		HWND                      g_gameWindow = nullptr; // 面板的 owner：跟随游戏窗口的 Z 序
		HWND                      g_list = nullptr;
		HWND                      g_query = nullptr;
		HWND                      g_sourceCombo = nullptr;
		HWND                      g_status = nullptr;
		HWND                      g_hint = nullptr;
		HWND                      g_volumeText = nullptr;
		HWND                      g_volumeBar = nullptr;
		HWND                      g_modeButton = nullptr;
		HWND                      g_vipStatus = nullptr;
		HWND                      g_accountsButton = nullptr;
		HWND                      g_settingsButton = nullptr;
		HWND                      g_setMute = nullptr;
		HWND                      g_setLyric = nullptr;
		HWND                      g_setPanel = nullptr;
		HWND                      g_setAutoBridge = nullptr;
		HWND                      g_setNetease = nullptr;
		HWND                      g_setQQ = nullptr;
		HWND                      g_setSpotify = nullptr;
		HWND                      g_setApple = nullptr;
		HWND                      g_positionCombo = nullptr;
		HWND                      g_libraryEdit = nullptr;
		HWND                      g_setTranslation = nullptr;
		HWND                      g_setKaraoke = nullptr;
		HWND                      g_setColorEdit = nullptr;
		HWND                      g_loginStatus = nullptr;
		HWND                      g_accountControls[6]{}; // 5 个账户按钮 + 登录状态
		HWND                      g_settingsControls[32]{}; // 设置层控件（含静态说明），须容纳全部新增项
		std::size_t               g_settingsControlCount = 0;
		HFONT                     g_font = nullptr;
		HBRUSH                    g_panelBrush = nullptr;
		bool                      g_ownedFont = false;
		bool                      g_accountsExpanded = false;
		bool                      g_settingsExpanded = false;
		bool                      g_settingsLoaded = false;
		bool                      g_hintIsError = false;
		bool                      g_volumeDragging = false;
		bool                      g_isVip = false;
		std::string               g_source = "local";
		std::vector<std::string>  g_sources;
		std::string               g_sourceSignature;
		std::vector<std::string>  g_ids;
		std::vector<bool>         g_vipFlags;
		std::string               g_listSignature;
		float                     g_volume = 0.5f;
		bool                      g_hotkeyRegistered = false;
		bool                      g_hotkeyWasDown = false;
		bool                      g_gameAligned = false;

		std::wstring Utf8ToWide(std::string_view a_text)
		{
			if (a_text.empty()) {
				return {};
			}
			const int size = ::MultiByteToWideChar(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()), nullptr, 0);
			if (size <= 0) {
				return {};
			}
			std::wstring result(static_cast<std::size_t>(size), L'\0');
			::MultiByteToWideChar(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()), result.data(), size);
			return result;
		}

		std::string WideToUtf8(std::wstring_view a_text)
		{
			if (a_text.empty()) {
				return {};
			}
			const int size = ::WideCharToMultiByte(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()), nullptr, 0, nullptr, nullptr);
			if (size <= 0) {
				return {};
			}
			std::string result(static_cast<std::size_t>(size), '\0');
			::WideCharToMultiByte(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()), result.data(), size, nullptr, nullptr);
			return result;
		}

		struct GameWindowPick
		{
			HWND          handle = nullptr;
			std::uint64_t area   = 0;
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
			if (width < 480 || height < 360) {
				return TRUE;
			}
			auto* pick = reinterpret_cast<GameWindowPick*>(a_param);
			const auto area = static_cast<std::uint64_t>(width * height);
			if (area > pick->area) {
				pick->area = area;
				pick->handle = a_window;
			}
			return TRUE;
		}

		HWND FindGameWindow()
		{
			GameWindowPick pick;
			::EnumWindows(&PickGameWindow, reinterpret_cast<LPARAM>(&pick));
			return pick.handle;
		}

		// 启动时把面板放到游戏客户区左上角（留 8px 内边距）。
		// 同时维护 owner 关系：面板是游戏窗口的 owned popup，Z 序永远在游戏之上，
		// 但自身不带 WS_EX_TOPMOST，切到别的程序时随游戏一起沉下去。
		bool AlignToGameWindow()
		{
			if (!g_window) {
				return false;
			}
			const HWND game = FindGameWindow();
			if (!game) {
				return false;
			}
			// 游戏窗口晚于插件创建、或中途重建（改分辨率/全屏切换）时同步 owner。
			if (game != g_gameWindow) {
				g_gameWindow = game;
				::SetWindowLongPtrW(g_window, GWLP_HWNDPARENT,
					reinterpret_cast<LONG_PTR>(game));
			}
			if (!g_gameAligned) {
				RECT client{};
				if (!::GetClientRect(game, &client)) {
					return false;
				}
				POINT origin{ client.left, client.top };
				if (!::ClientToScreen(game, &origin)) {
					return false;
				}
				constexpr int margin = 8;
				const int clientWidth = client.right - client.left;
				const int clientHeight = client.bottom - client.top;
				const int baseX = static_cast<int>(origin.x);
				const int baseY = static_cast<int>(origin.y);
				const int maxX = baseX + (std::max)(0, clientWidth - kWindowWidth - margin * 2);
				const int maxY = baseY + (std::max)(0, clientHeight - kWindowHeight - margin * 2);
				const int x = (std::min)(baseX + margin, maxX);
				const int y = (std::min)(baseY + margin, maxY);
				// 不动 Z 序：owner 关系已经保证面板在游戏窗口之上。
				::SetWindowPos(g_window, nullptr, x, y, 0, 0,
					SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
				g_gameAligned = true;
			}
			return true;
		}

		// 不常驻置顶：显示时保留当前 Z 序（owner 保证在游戏上方），也不抢游戏焦点。
		void TogglePanel()
		{
			if (!g_window) {
				return;
			}
			if (::IsWindowVisible(g_window)) {
				::ShowWindow(g_window, SW_HIDE);
			} else {
				::SetWindowPos(g_window, nullptr, 0, 0, 0, 0,
					SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOZORDER);
			}
		}

		std::wstring GetWindowTextUtf8(HWND a_window)
		{
			const int length = ::GetWindowTextLengthW(a_window);
			if (length <= 0) {
				return {};
			}
			std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
			::GetWindowTextW(a_window, buffer.data(), static_cast<int>(buffer.size()));
			buffer.resize(static_cast<std::size_t>(length));
			return buffer;
		}

		std::string UrlEncode(std::string_view a_text)
		{
			static constexpr char kHex[] = "0123456789ABCDEF";
			std::string result;
			for (const unsigned char byte : a_text) {
				if (std::isalnum(byte) || byte == '-' || byte == '_' || byte == '.' || byte == '~') {
					result.push_back(static_cast<char>(byte));
				} else if (byte == ' ') {
					result.push_back('+');
				} else {
					result.push_back('%');
					result.push_back(kHex[byte >> 4]);
					result.push_back(kHex[byte & 0xF]);
				}
			}
			return result;
		}

		std::string HttpRequest(std::wstring_view a_method, std::string_view a_path)
		{
			HINTERNET session = ::WinHttpOpen(L"MusicPlayerPanel/0.3", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
				WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
			if (!session) {
				return {};
			}
			::WinHttpSetTimeouts(session, 700, 700, 700, 700);
			HINTERNET connect = ::WinHttpConnect(session, Utf8ToWide(g_options.host).c_str(), g_options.port, 0);
			if (!connect) {
				::WinHttpCloseHandle(session);
				return {};
			}
			HINTERNET request = ::WinHttpOpenRequest(connect, a_method.data(), Utf8ToWide(a_path).c_str(),
				nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
			if (!request) {
				::WinHttpCloseHandle(connect);
				::WinHttpCloseHandle(session);
				return {};
			}

			std::string body;
			if (::WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
				WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && ::WinHttpReceiveResponse(request, nullptr)) {
				DWORD available = 0;
				while (::WinHttpQueryDataAvailable(request, &available) && available > 0) {
					std::string chunk(available, '\0');
					DWORD read = 0;
					if (!::WinHttpReadData(request, chunk.data(), available, &read)) {
						break;
					}
					body.append(chunk.data(), read);
				}
			}

			::WinHttpCloseHandle(request);
			::WinHttpCloseHandle(connect);
			::WinHttpCloseHandle(session);
			return body;
		}

		void Post(std::string_view a_action, std::string_view a_query)
		{
			std::string path = "/api/";
			path.append(a_action);
			if (!a_query.empty()) {
				path.push_back('?');
				path.append(a_query);
			}
			HttpRequest(L"POST", path);
		}

		void SetText(HWND a_window, std::string_view a_utf8)
		{
			::SetWindowTextW(a_window, Utf8ToWide(a_utf8).c_str());
		}

		void SetTextWide(HWND a_window, const wchar_t* a_text)
		{
			::SetWindowTextW(a_window, a_text);
		}

		std::string CurrentSource()
		{
			return g_source;
		}

		std::string CurrentTrackId()
		{
			const auto selection = ::SendMessageW(g_list, LB_GETCURSEL, 0, 0);
			if (selection == LB_ERR || selection < 0 || static_cast<std::size_t>(selection) >= g_ids.size()) {
				return {};
			}
			return g_ids[static_cast<std::size_t>(selection)];
		}

		void SetRounded(HWND a_window, int a_radius)
		{
			if (!a_window) {
				return;
			}
			RECT rect{};
			::GetWindowRect(a_window, &rect);
			const int width = rect.right - rect.left;
			const int height = rect.bottom - rect.top;
			if (width <= 0 || height <= 0) {
				return;
			}
			HRGN region = ::CreateRoundRectRgn(0, 0, width + 1, height + 1, a_radius, a_radius);
			if (region) {
				::SetWindowRgn(a_window, region, TRUE);
			}
		}

		HFONT MakeFont()
		{
			HFONT font = ::CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
				OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
				L"Microsoft YaHei");
			if (font) {
				g_ownedFont = true;
				return font;
			}
			g_ownedFont = false;
			return static_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT));
		}

		HWND AddButton2(HWND a_parent, const wchar_t* a_text, int a_id, int a_x, int a_y, int a_width);

		bool IsChecked(HWND a_window)
		{
			return a_window && ::SendMessageW(a_window, BM_GETCHECK, 0, 0) == BST_CHECKED;
		}

		void RememberSettingControl(HWND a_control)
		{
			if (a_control && g_settingsControlCount < std::size(g_settingsControls)) {
				g_settingsControls[g_settingsControlCount++] = a_control;
			}
		}

		HWND AddSettingCheckbox(HWND a_parent, const wchar_t* a_text, int a_id, int a_x, int a_y, int a_width)
		{
			const HWND control = ::CreateWindowExW(0, L"BUTTON", a_text,
				WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, a_x, a_y, a_width, 24, a_parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(a_id)), ::GetModuleHandleW(nullptr), nullptr);
			RememberSettingControl(control);
			return control;
		}

		HWND AddSettingStatic(HWND a_parent, const wchar_t* a_text, int a_id,
			int a_x, int a_y, int a_width, int a_height = 24)
		{
			const HWND control = ::CreateWindowExW(0, L"STATIC", a_text,
				WS_CHILD | WS_VISIBLE | SS_LEFT, a_x, a_y, a_width, a_height, a_parent,
				reinterpret_cast<HMENU>(static_cast<INT_PTR>(a_id)), ::GetModuleHandleW(nullptr), nullptr);
			RememberSettingControl(control);
			return control;
		}

		void UpdateVolumeLabel(float a_volume)
		{
			if (g_volumeText) {
				const int percent = static_cast<int>(a_volume * 100.0f + 0.5f);
				SetTextWide(g_volumeText, (std::to_wstring(percent) + L"%").c_str());
			}
		}

		void AddButton(HWND a_parent, const wchar_t* a_text, int a_id, int a_x, int a_y, int a_width, int a_height = 28)
		{
			::CreateWindowExW(0, L"BUTTON", a_text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
				a_x, a_y, a_width, a_height, a_parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(a_id)),
				::GetModuleHandleW(nullptr), nullptr);
		}

		void DrawButton(DRAWITEMSTRUCT* a_item)
		{
			if (!a_item || a_item->hwndItem == nullptr) {
				return;
			}
			const bool pressed = (a_item->itemState & ODS_SELECTED) != 0;
			const bool disabled = (a_item->itemState & ODS_DISABLED) != 0;
			const COLORREF fill = disabled ? kPanel : (pressed ? kButtonPressed : kButton);
			HBRUSH brush = ::CreateSolidBrush(fill);
			HPEN pen = ::CreatePen(PS_SOLID, 1, kBorder);
			HBRUSH oldBrush = static_cast<HBRUSH>(::SelectObject(a_item->hDC, brush));
			HPEN oldPen = static_cast<HPEN>(::SelectObject(a_item->hDC, pen));
			::RoundRect(a_item->hDC, a_item->rcItem.left, a_item->rcItem.top,
				a_item->rcItem.right, a_item->rcItem.bottom, 12, 12);
			::SelectObject(a_item->hDC, oldBrush);
			::SelectObject(a_item->hDC, oldPen);
			::DeleteObject(brush);
			::DeleteObject(pen);

			wchar_t text[128]{};
			::GetWindowTextW(a_item->hwndItem, text, static_cast<int>(std::size(text)));
			RECT bounds = a_item->rcItem;
			HFONT oldFont = g_font ? static_cast<HFONT>(::SelectObject(a_item->hDC, g_font)) : nullptr;
			::SetBkMode(a_item->hDC, TRANSPARENT);
			::SetTextColor(a_item->hDC, disabled ? kSubText : kText);
			::DrawTextW(a_item->hDC, text, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			if (oldFont) {
				::SelectObject(a_item->hDC, oldFont);
			}
		}

		void DrawListItem(DRAWITEMSTRUCT* a_item)
		{
			if (!a_item || a_item->itemID == static_cast<UINT>(-1)) {
				return;
			}
			const bool selected = (a_item->itemState & ODS_SELECTED) != 0;
			HBRUSH brush = ::CreateSolidBrush(selected ? kAccent : kPanel);
			::FillRect(a_item->hDC, &a_item->rcItem, brush);
			::DeleteObject(brush);

			wchar_t text[512]{};
			::SendMessageW(a_item->hwndItem, LB_GETTEXT, a_item->itemID, reinterpret_cast<LPARAM>(text));
			RECT bounds = a_item->rcItem;
			bounds.left += 10;
			HFONT oldFont = g_font ? static_cast<HFONT>(::SelectObject(a_item->hDC, g_font)) : nullptr;
			::SetBkMode(a_item->hDC, TRANSPARENT);
			// 会员曲目用金色标记，非会员双击会收到明确提示。
			const bool vip = a_item->itemID < g_vipFlags.size() && g_vipFlags[a_item->itemID];
			::SetTextColor(a_item->hDC, selected ? RGB(255, 255, 255) : (vip ? kVipGold : kText));
			::DrawTextW(a_item->hDC, text, -1, &bounds, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
			if (oldFont) {
				::SelectObject(a_item->hDC, oldFont);
			}
		}

		// 平台下拉框：桥接返回可用平台后重建选项，并同步当前选择。
		void SyncSourceCombo(const std::vector<std::string>& a_sources)
		{
			if (!g_sourceCombo || a_sources.empty()) {
				return;
			}
			std::string signature;
			for (const auto& source : a_sources) {
				signature += source + "\n";
			}
			if (signature != g_sourceSignature) {
				g_sourceSignature = std::move(signature);
				::SendMessageW(g_sourceCombo, CB_RESETCONTENT, 0, 0);
				for (const auto& source : a_sources) {
					const auto text = Utf8ToWide(source);
					::SendMessageW(g_sourceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
				}
			}
			const auto text = Utf8ToWide(g_source);
			const auto index = ::SendMessageW(g_sourceCombo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
				reinterpret_cast<LPARAM>(text.c_str()));
			if (index != CB_ERR && index != ::SendMessageW(g_sourceCombo, CB_GETCURSEL, 0, 0)) {
				::SendMessageW(g_sourceCombo, CB_SETCURSEL, index, 0);
			}
		}

		void SelectSourceFromCombo()
		{
			if (!g_sourceCombo) {
				return;
			}
			const auto index = ::SendMessageW(g_sourceCombo, CB_GETCURSEL, 0, 0);
			if (index == CB_ERR || index < 0 || static_cast<std::size_t>(index) >= g_sources.size()) {
				return;
			}
			g_source = g_sources[static_cast<std::size_t>(index)];
			Post("all", "source=" + UrlEncode(g_source));
		}

		void ToggleAccounts()
		{
			g_accountsExpanded = !g_accountsExpanded;
			if (g_accountsExpanded && g_settingsExpanded) {
				g_settingsExpanded = false;
				for (const HWND control : g_settingsControls) {
					if (control) { ::ShowWindow(control, SW_HIDE); }
				}
				SetTextWide(g_settingsButton, L"设置 ▾");
			}
			const int command = g_accountsExpanded ? SW_SHOWNOACTIVATE : SW_HIDE;
			for (const HWND control : g_accountControls) {
				if (control) {
					::ShowWindow(control, command);
				}
			}
			SetTextWide(g_accountsButton, g_accountsExpanded ? L"账户 ▴" : L"账户 ▾");
			if (g_list) {
				::ShowWindow(g_list, SW_SHOWNOACTIVATE);
				::MoveWindow(g_list, kListX, kListY, kListW,
					g_accountsExpanded ? kListHExpanded : kListHCollapsed, TRUE);
			}
			::InvalidateRect(g_window, nullptr, TRUE);
		}

		void ToggleSettings()
		{
			g_settingsExpanded = !g_settingsExpanded;
			if (g_settingsExpanded && g_accountsExpanded) {
				g_accountsExpanded = false;
				for (const HWND control : g_accountControls) {
					if (control) { ::ShowWindow(control, SW_HIDE); }
				}
				SetTextWide(g_accountsButton, L"账户 ▾");
			}
			const int command = g_settingsExpanded ? SW_SHOWNOACTIVATE : SW_HIDE;
			for (const HWND control : g_settingsControls) {
				if (control) { ::ShowWindow(control, command); }
			}
			SetTextWide(g_settingsButton, g_settingsExpanded ? L"设置 ▴" : L"设置 ▾");
			if (g_list) {
				::ShowWindow(g_list, g_settingsExpanded ? SW_HIDE : SW_SHOWNOACTIVATE);
			}
			::InvalidateRect(g_window, nullptr, TRUE);
		}

		void SyncSettingsControls(const json& a_settings, const json& a_providers)
		{
			if (g_settingsLoaded) {
				return;
			}
			g_settingsLoaded = true;
			::SendMessageW(g_setMute, BM_SETCHECK,
				a_settings.value("mute_game_music", true) ? BST_CHECKED : BST_UNCHECKED, 0);
			::SendMessageW(g_setLyric, BM_SETCHECK,
				a_settings.value("lyric_subtitle", true) ? BST_CHECKED : BST_UNCHECKED, 0);
			::SendMessageW(g_setPanel, BM_SETCHECK,
				a_settings.value("show_panel_on_start", true) ? BST_CHECKED : BST_UNCHECKED, 0);
			::SendMessageW(g_setAutoBridge, BM_SETCHECK,
				a_settings.value("auto_start_bridge", true) ? BST_CHECKED : BST_UNCHECKED, 0);
			const auto position = Utf8ToWide(a_settings.value("lyric_position", std::string{ "top" }));
			::SendMessageW(g_positionCombo, CB_SETCURSEL,
				::SendMessageW(g_positionCombo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
					reinterpret_cast<LPARAM>(position.c_str())), 0);
			::SendMessageW(g_setTranslation, BM_SETCHECK,
				a_settings.value("lyric_translation", false) ? BST_CHECKED : BST_UNCHECKED, 0);
			::SendMessageW(g_setKaraoke, BM_SETCHECK,
				a_settings.value("lyric_karaoke", false) ? BST_CHECKED : BST_UNCHECKED, 0);
			SetText(g_setColorEdit, a_settings.value("lyric_color", std::string{ "F0E8D6" }));
			for (const auto& provider : a_providers) {
				const auto name = provider.value("name", "");
				HWND control = nullptr;
				if (name == "netease") { control = g_setNetease; }
				else if (name == "qq") { control = g_setQQ; }
				else if (name == "spotify") { control = g_setSpotify; }
				else if (name == "apple") { control = g_setApple; }
				if (control) {
					::SendMessageW(control, BM_SETCHECK,
						provider.value("enabled", false) ? BST_CHECKED : BST_UNCHECKED, 0);
				}
			}
		}

		void SaveSettings()
		{
			const auto flag = [](HWND a_control) { return IsChecked(a_control) ? "1" : "0"; };
			const std::string position = WideToUtf8(GetWindowTextUtf8(g_positionCombo));
			std::string query;
			query += "mute_game_music=" + std::string{ flag(g_setMute) };
			query += "&lyric_subtitle=" + std::string{ flag(g_setLyric) };
			query += "&show_panel_on_start=" + std::string{ flag(g_setPanel) };
			query += "&auto_start_bridge=" + std::string{ flag(g_setAutoBridge) };
			query += "&lyric_position=" + UrlEncode(position);
			query += "&lyric_translation=" + std::string{ flag(g_setTranslation) };
			query += "&lyric_karaoke=" + std::string{ flag(g_setKaraoke) };
			query += "&lyric_color=" + UrlEncode(WideToUtf8(GetWindowTextUtf8(g_setColorEdit)));
			query += "&netease.enabled=" + std::string{ flag(g_setNetease) };
			query += "&qq.enabled=" + std::string{ flag(g_setQQ) };
			query += "&spotify.enabled=" + std::string{ flag(g_setSpotify) };
			query += "&apple.enabled=" + std::string{ flag(g_setApple) };
			query += "&library_path=" + UrlEncode(WideToUtf8(GetWindowTextUtf8(g_libraryEdit)));
			Post("settings", query);

			// 音量条改动由 /api/volume 自动持久化；这里同步 UI 开关到真实 cfg，重启仍保持。
			if (!g_options.configPath.empty()) {
				std::vector<std::pair<std::string, std::string>> values{
					{ "mute_game_music", flag(g_setMute) },
					{ "lyric_subtitle", flag(g_setLyric) },
					{ "show_panel_on_start", flag(g_setPanel) },
					{ "auto_start_bridge", flag(g_setAutoBridge) },
					{ "lyric_subtitle_position", position },
					{ "lyric_translation", flag(g_setTranslation) },
					{ "lyric_karaoke", flag(g_setKaraoke) },
					{ "lyric_color", WideToUtf8(GetWindowTextUtf8(g_setColorEdit)) },
					{ "volume", std::to_string(g_volume) },
				};
				::MusicPlayer::UpdateConfigFile(g_options.configPath, values);
			}
		}

		void RefreshImpl();

		void Refresh()
		{
			// WM_TIMER 回调：异常绝不能穿过 Windows 消息边界。
			try {
				RefreshImpl();
			} catch (const std::exception& error) {
				WARN("companion refresh aborted: {}", error.what());
			} catch (...) {
				WARN("companion refresh aborted by unknown exception");
			}
		}

		void RefreshImpl()
		{
			const auto body = HttpRequest(L"GET", "/api/status");
			if (body.empty()) {
				return;
			}
			json data;
			try {
				data = json::parse(body);
			} catch (const std::exception&) {
				return;
			}

			const std::string state = data.value("state", "stopped");
			const std::string stateText = state == "playing" ? "播放中" : (state == "paused" ? "已暂停" : "未播放");
			const std::string status = stateText + "  " + data.value("title", "") + " — " + data.value("artist", "");
			SetText(g_status, status);

			// 播放错误只在面板独立提示行显示（带 TTL，8 秒后消失），歌词只走字幕层。
			const std::string error = data.value("error", "");
			const std::string info = data.value("hint", "");
			g_hintIsError = !error.empty();
			const std::string hint = g_hintIsError ? error : info;
			SetText(g_hint, hint);
			if (g_hint) {
				::ShowWindow(g_hint, hint.empty() ? SW_HIDE : SW_SHOWNOACTIVATE);
			}

			if (data.contains("volume") && data["volume"].is_number()) {
				const double raw = data["volume"].get<double>();
				g_volume = static_cast<float>(std::clamp(raw, 0.0, 1.0));
			}
			UpdateVolumeLabel(g_volume);
			if (g_volumeBar && !g_volumeDragging) {
				::SendMessageW(g_volumeBar, TBM_SETPOS, TRUE,
					static_cast<LPARAM>(static_cast<int>(g_volume * 100.0f + 0.5f)));
			}

			const std::string mode = data.value("play_mode", "sequence");
			SetText(g_modeButton, mode == "shuffle" ? "随机" : (mode == "loop" ? "循环" : "顺序"));

			if (data.contains("settings") && data["settings"].is_object() && data.contains("providers")) {
				SyncSettingsControls(data["settings"], data["providers"]);
			}
			if (g_libraryEdit && ::GetWindowTextLengthW(g_libraryEdit) == 0) {
				SetText(g_libraryEdit, data.value("library_path", ""));
			}

			// 会员状态常驻标题栏，切到哪家显示哪家。
			if (data.contains("vip")) {
				const auto& vip = data["vip"];
				g_isVip = vip.value("is_vip", false);
				SetText(g_vipStatus, vip.value("label", ""));
			}

			// 常驻信息（如「已读取 QQ 账号…」）放账户层状态行，不再占用歌词/错误行。
			std::string loginText = data.value("hint", "");
			if (data.contains("logins")) {
				for (const auto& item : data["logins"]) {
					const auto message = item.value("message", "");
					if (message.empty()) {
						continue;
					}
					if (!loginText.empty()) {
						loginText += " | ";
					}
					loginText += item.value("label", "") + ": " + message;
				}
			}
			if (data.contains("spotify")) {
				const auto& spotify = data["spotify"];
				const std::string spotifyStatus = spotify.value("token", false) ? "已授权"
					: (spotify.value("client_configured", false) ? "待授权" : "需 client_id");
				if (!loginText.empty()) {
					loginText += " | ";
				}
				loginText += "Spotify: " + spotifyStatus;
			}
			SetText(g_loginStatus, loginText);

			std::vector<std::string> sources;
			if (data.contains("providers")) {
				for (const auto& provider : data["providers"]) {
					const auto name = provider.value("name", "");
					if (!name.empty()) {
						sources.push_back(name);
					}
				}
			}
			if (!sources.empty()) {
				g_sources = std::move(sources);
			}
			const auto current = data.value("current_source", std::string{ "local" });
			if (current != g_source) {
				g_source = current;
			}
			SyncSourceCombo(g_sources);

			g_ids.clear();
			g_vipFlags.clear();
			std::string signature;
			if (data.contains("tracks")) {
				for (const auto& track : data["tracks"]) {
					g_ids.push_back(track.value("id", ""));
					g_vipFlags.push_back(track.value("vip", false));
					signature += track.value("label", "") + "\n";
				}
			}
			if (signature != g_listSignature) {
				g_listSignature = signature;
				::SendMessageW(g_list, LB_RESETCONTENT, 0, 0);
				if (data.contains("tracks")) {
					for (const auto& track : data["tracks"]) {
						const auto label = Utf8ToWide(track.value("label", ""));
						::SendMessageW(g_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
					}
				}
			}
		}

		void HandleCommand(WPARAM a_wparam)
		{
			switch (LOWORD(a_wparam)) {
			case kIdAccounts:
				ToggleAccounts();
				break;
			case kIdSettingsButton:
				ToggleSettings();
				break;
			case kIdSaveSettings:
				SaveSettings();
				break;
			case kIdSearch: {
				const auto query = WideToUtf8(GetWindowTextUtf8(g_query));
				Post("search", "value=" + UrlEncode(query) + "&source=" + UrlEncode(CurrentSource()));
				break;
			}
			case kIdAll:
				Post("all", "source=" + UrlEncode(CurrentSource()));
				break;
			case kIdFavorites:
				Post("favorites", "source=" + UrlEncode(CurrentSource()));
				break;
			case kIdQQFavorites:
				Post("favorites", "source=qq");
				break;
			case kIdPrev:
				Post("prev", {});
				break;
			case kIdToggle:
				Post("toggle", {});
				break;
			case kIdNext:
				Post("next", {});
				break;
			case kIdStop:
				Post("stop", {});
				break;
			case kIdMode:
				Post("mode", "value=cycle");
				break;
			case kIdFavorite:
				Post("favorite", "value=" + UrlEncode(CurrentTrackId()));
				break;
			case kIdVolDown:
				Post("volume", "delta=-0.05");
				break;
			case kIdVolUp:
				Post("volume", "delta=0.05");
				break;
			case kIdLoginNetease:
				Post("login", "source=netease");
				break;
			case kIdLoginQQ:
				Post("login", "source=qq");
				break;
			case kIdLoginSpotify:
				Post("login", "source=spotify");
				break;
			case kIdOpenPlayer:
				Post("open_player", {});
				break;
			case kIdHide:
				::ShowWindow(g_window, SW_HIDE);
				break;
			default:
				break;
			}
		}

		LRESULT CALLBACK WindowProc(HWND a_window, UINT a_message, WPARAM a_wparam, LPARAM a_lparam)
		{
			switch (a_message) {
			case WM_CREATE: {
				g_panelBrush = ::CreateSolidBrush(kPanel);
				g_font = MakeFont();
				const auto instance = ::GetModuleHandleW(nullptr);

				// 标题栏：会员状态 + 账户折叠开关 + 隐藏
				g_vipStatus = ::CreateWindowExW(0, L"STATIC", L"会员状态未知",
					WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 200, 8, 214, 28, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdVip)), instance, nullptr);
				g_accountsButton = ::CreateWindowExW(0, L"BUTTON", L"账户 ▾",
					WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 420, 8, 82, 28, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAccounts)), instance, nullptr);
				AddButton(a_window, L"×", kIdHide, kWindowWidth - 44, 8, 34, 28);

				// 主层：正在播放 / 提示 / 平台下拉框 / 搜索 / 播放控制
				g_status = ::CreateWindowExW(0, L"STATIC", nullptr,
					WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS, 16, 50, 588, 26, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatus)), instance, nullptr);
				g_hint = ::CreateWindowExW(0, L"STATIC", nullptr,
					WS_CHILD | SS_LEFTNOWORDWRAP, 16, 78, 588, 24, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdHint)), instance, nullptr);

				g_sourceCombo = ::CreateWindowExW(0, L"COMBOBOX", nullptr,
					WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED |
					CBS_HASSTRINGS | WS_VSCROLL,
					16, 108, 120, 200, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSource)), instance, nullptr);
				::SendMessageW(g_sourceCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"local"));
				::SendMessageW(g_sourceCombo, CB_SETCURSEL, 0, 0);
				g_query = ::CreateWindowExW(0, L"EDIT", nullptr,
					WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 144, 108, 280, 28, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdQuery)), instance, nullptr);
				AddButton(a_window, L"搜索", kIdSearch, 432, 108, 56);
				AddButton(a_window, L"全部", kIdAll, 494, 108, 56);
				AddButton(a_window, L"收藏", kIdFavorites, 556, 108, 48);

				AddButton(a_window, L"上一首", kIdPrev, 16, 142, 76);
				AddButton(a_window, L"播放/暂停", kIdToggle, 100, 142, 100);
				AddButton(a_window, L"下一首", kIdNext, 208, 142, 76);
				AddButton(a_window, L"停止", kIdStop, 292, 142, 60);
				AddButton(a_window, L"收藏曲目", kIdFavorite, 360, 142, 76);
				g_settingsButton = AddButton2(a_window, L"设置 ▾", kIdSettingsButton, 442, 142, 82);
				::SendMessageW(g_settingsButton, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
				g_modeButton = AddButton2(a_window, L"顺序", kIdMode, 530, 142, 74);

				// 音量条：拖动即调音量并持久化，旁边保留 ± 微调与百分比读数。
				::CreateWindowExW(0, L"STATIC", L"音量",
					WS_CHILD | WS_VISIBLE | SS_LEFT, 16, 176, 34, 26, a_window,
					nullptr, instance, nullptr);
				g_volumeBar = ::CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
					WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS | TBS_TOOLTIPS,
					52, 174, 368, 30, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdVolumeBar)), instance, nullptr);
				::SendMessageW(g_volumeBar, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
				::SendMessageW(g_volumeBar, TBM_SETPOS, TRUE, 50);
				g_volumeText = ::CreateWindowExW(0, L"STATIC", L"50%",
					WS_CHILD | WS_VISIBLE | SS_CENTER, 424, 176, 44, 26, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdVolumeText)), instance, nullptr);
				AddButton(a_window, L"音量-", kIdVolDown, 474, 174, 56);
				AddButton(a_window, L"音量+", kIdVolUp, 536, 174, 56);

				g_list = ::CreateWindowExW(0, L"LISTBOX", nullptr,
					WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED,
					kListX, kListY, kListW, kListHCollapsed, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)), instance, nullptr);

				// 账户层（默认隐藏，点「账户」展开）
				g_accountControls[0] = AddButton2(a_window, L"登录网易云", kIdLoginNetease, 16, kAccountRowY, 108);
				g_accountControls[1] = AddButton2(a_window, L"登录 QQ", kIdLoginQQ, 132, kAccountRowY, 96);
				g_accountControls[2] = AddButton2(a_window, L"登录 Spotify", kIdLoginSpotify, 236, kAccountRowY, 116);
				g_accountControls[3] = AddButton2(a_window, L"播放器", kIdOpenPlayer, 360, kAccountRowY, 72);
				g_accountControls[4] = AddButton2(a_window, L"QQ收藏", kIdQQFavorites, 440, kAccountRowY, 84);
				g_loginStatus = ::CreateWindowExW(0, L"STATIC", nullptr,
					WS_CHILD | SS_LEFT | SS_ENDELLIPSIS, 16, kLoginStatusY, 588, 28, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLoginStatus)), instance, nullptr);
				g_accountControls[5] = g_loginStatus;
				for (const HWND control : g_accountControls) {
					if (control) {
						::ShowWindow(control, SW_HIDE);
					}
				}

				// 设置层（与账户层互斥）：开关 + 平台启用 + 曲库目录 + 即时保存。
				g_setMute = AddSettingCheckbox(a_window, L"静音游戏 BGM", kIdSetMute, 16, kSettingsY + 8, 150);
				g_setLyric = AddSettingCheckbox(a_window, L"歌词字幕", kIdSetLyric, 176, kSettingsY + 8, 120);
				g_setPanel = AddSettingCheckbox(a_window, L"随游戏显示面板", kIdSetPanel, 306, kSettingsY + 8, 150);
				g_setAutoBridge = AddSettingCheckbox(a_window, L"自动启动桥接", kIdSetAutoBridge, 466, kSettingsY + 8, 140);

				AddSettingStatic(a_window, L"字幕位置", 0, 16, kSettingsY + 42, 70);
				g_positionCombo = ::CreateWindowExW(0, L"COMBOBOX", nullptr,
					WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL,
					90, kSettingsY + 40, 100, 120, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSetPosition)), instance, nullptr);
				::SendMessageW(g_positionCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"top"));
				::SendMessageW(g_positionCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"bottom"));
				::SendMessageW(g_positionCombo, CB_SETCURSEL, 0, 0);
				RememberSettingControl(g_positionCombo);

				AddSettingStatic(a_window, L"平台开关", 0, 206, kSettingsY + 42, 66);
				g_setNetease = AddSettingCheckbox(a_window, L"网易云", kIdSetNetease, 276, kSettingsY + 42, 78);
				g_setQQ = AddSettingCheckbox(a_window, L"QQ", kIdSetQQ, 360, kSettingsY + 42, 54);
				g_setSpotify = AddSettingCheckbox(a_window, L"Spotify", kIdSetSpotify, 420, kSettingsY + 42, 82);
				g_setApple = AddSettingCheckbox(a_window, L"Apple", kIdSetApple, 508, kSettingsY + 42, 78);

				AddSettingStatic(a_window, L"本地曲库", 0, 16, kSettingsY + 78, 70);
				g_libraryEdit = ::CreateWindowExW(0, L"EDIT", nullptr,
					WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 90, kSettingsY + 76, 440, 26, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSetLibrary)), instance, nullptr);
				RememberSettingControl(g_libraryEdit);

				// 歌词显示设置：中文翻译、卡拉OK 渐变与歌词颜色。
				g_setTranslation = AddSettingCheckbox(a_window, L"中文翻译", kIdSetTranslation, 16, kSettingsY + 110, 88);
				g_setKaraoke = AddSettingCheckbox(a_window, L"卡拉OK", kIdSetKaraoke, 110, kSettingsY + 110, 88);
				AddSettingStatic(a_window, L"歌词颜色", 0, 206, kSettingsY + 112, 58);
				g_setColorEdit = ::CreateWindowExW(0, L"EDIT", L"F0E8D6",
					WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 268, kSettingsY + 110, 84, 26, a_window,
					reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSetColor)), instance, nullptr);
				RememberSettingControl(g_setColorEdit);
				AddSettingStatic(a_window, L"6 位 RGB，如 F0E8D6", 0, 358, kSettingsY + 112, 220);
				::SetWindowTheme(g_setColorEdit, L"DarkMode_Explorer", nullptr);
				SetRounded(g_setColorEdit, 8);
				::SendMessageW(g_setColorEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

				const HWND saveButton = AddButton2(a_window, L"保存设置", kIdSaveSettings, 16, kSettingsY + 146, 100);
				RememberSettingControl(saveButton);
				AddSettingStatic(a_window,
					L"音量条自动保存；保存设置即时生效并写回 cfg。",
					0, 130, kSettingsY + 146, 474, 24);
				AddSettingStatic(a_window,
					L"快捷键 Alt+M 显隐；Ctrl+Alt+Home 播放/暂停、End 停止、←/→ 切歌、↑/↓ 音量",
					0, 16, kSettingsY + 180, 588, 24);
				AddSettingStatic(a_window,
					L"歌词：网易云/QQ 拉取 LRC 与中文翻译；卡拉OK 渐亮；无歌词静默跳过",
					0, 16, kSettingsY + 212, 588, 24);
				for (const HWND control : g_settingsControls) {
					if (control) {
						::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
						::ShowWindow(control, SW_HIDE);
					}
				}

				::SetWindowTheme(g_positionCombo, L"DarkMode_Explorer", nullptr);
				::SetWindowTheme(g_libraryEdit, L"DarkMode_Explorer", nullptr);
				SetRounded(g_libraryEdit, 8);
				::SendMessageW(g_positionCombo, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
				::SendMessageW(g_libraryEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);

				::SetWindowTheme(g_list, L"DarkMode_Explorer", nullptr);
				::SetWindowTheme(g_query, L"DarkMode_Explorer", nullptr);
				::SetWindowTheme(g_sourceCombo, L"DarkMode_Explorer", nullptr);
				SetRounded(g_query, 8);
				SetRounded(g_list, 10);

				for (const HWND control : { g_query, g_list, g_sourceCombo, g_status, g_hint,
					g_volumeText, g_vipStatus, g_loginStatus }) {
					if (control) {
						::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
					}
				}
				g_hotkeyRegistered = ::RegisterHotKey(a_window, kHotkeyToggle, MOD_ALT, 'M') != FALSE;
				if (!g_hotkeyRegistered) {
					WARN("RegisterHotKey(Alt+M) failed: {}, using polling fallback", ::GetLastError());
					::SetTimer(a_window, kTimerHotkeyPoll, 100, nullptr);
				}
				::SetTimer(a_window, kTimerRefresh, 1500, nullptr);
				return 0;
			}
			case WM_COMMAND:
				if (HIWORD(a_wparam) == CBN_SELCHANGE && LOWORD(a_wparam) == kIdSource) {
					SelectSourceFromCombo();
					return 0;
				}
				HandleCommand(a_wparam);
				if (HIWORD(a_wparam) == LBN_DBLCLK && LOWORD(a_wparam) == kIdList) {
					Post("play", "id=" + UrlEncode(CurrentTrackId()));
				}
				return 0;
			case WM_HSCROLL: {
				if (reinterpret_cast<HWND>(a_lparam) == g_volumeBar) {
					const WPARAM code = LOWORD(a_wparam);
					// 拖动（THUMB*）与点击轨道（PAGE*/LINE*）都从 TBM_GETPOS 读实际位置，
					// 保证「直接点过去」也能生效；只有 ENDSCROLL 才结束拖动状态。
					if (code != SB_ENDSCROLL) {
						g_volumeDragging = true;
						const int percent = static_cast<int>(
							::SendMessageW(g_volumeBar, TBM_GETPOS, 0, 0));
						g_volume = static_cast<float>(percent) / 100.0f;
						UpdateVolumeLabel(g_volume);
						Post("volume", "value=" + std::to_string(g_volume));
					} else {
						g_volumeDragging = false;
					}
				}
				return 0;
			}
			case WM_HOTKEY:
				// Alt+M 显示 / 隐藏面板（全局注册失败时由轮询兜底）。
				TogglePanel();
				return 0;
			case WM_TIMER:
				if (a_wparam == kTimerRefresh) {
					Refresh();
				} else if (a_wparam == kTimerAlign) {
					// 持续跟踪 owner：游戏窗口重建时重新绑定；位置仍只对齐一次，不覆盖手动拖动。
					AlignToGameWindow();
				} else if (a_wparam == kTimerHotkeyPoll && !g_hotkeyRegistered) {
					const bool hotkey = (::GetAsyncKeyState(VK_MENU) & 0x8000) &&
						(::GetAsyncKeyState('M') & 0x8000);
					if (hotkey && !g_hotkeyWasDown) {
						TogglePanel();
					}
					g_hotkeyWasDown = hotkey;
				}
				return 0;
			case WM_ERASEBKGND: {
				RECT rect{};
				::GetClientRect(a_window, &rect);
				HBRUSH brush = ::CreateSolidBrush(kBackground);
				::FillRect(reinterpret_cast<HDC>(a_wparam), &rect, brush);
				::DeleteObject(brush);
				return TRUE;
			}
			case WM_PAINT: {
				PAINTSTRUCT paint{};
				HDC dc = ::BeginPaint(a_window, &paint);
				RECT rect{};
				::GetClientRect(a_window, &rect);
				RECT header{ 0, 0, rect.right, kHeaderHeight };
				HBRUSH brush = ::CreateSolidBrush(kPanel);
				::FillRect(dc, &header, brush);
				::DeleteObject(brush);
				HPEN pen = ::CreatePen(PS_SOLID, 1, kBorder);
				HPEN oldPen = static_cast<HPEN>(::SelectObject(dc, pen));
				::MoveToEx(dc, 0, kHeaderHeight, nullptr);
				::LineTo(dc, rect.right, kHeaderHeight);
				if (g_accountsExpanded && !g_settingsExpanded) {
					::MoveToEx(dc, 0, kListY + kListHExpanded + 4, nullptr);
					::LineTo(dc, rect.right, kListY + kListHExpanded + 4);
				}
				if (g_settingsExpanded) {
					::MoveToEx(dc, 0, kSettingsY + 136, nullptr);
					::LineTo(dc, rect.right, kSettingsY + 136);
				}
				::SelectObject(dc, oldPen);
				::DeleteObject(pen);

				HFONT oldFont = g_font ? static_cast<HFONT>(::SelectObject(dc, g_font)) : nullptr;
				::SetBkMode(dc, TRANSPARENT);
				::SetTextColor(dc, kText);
				RECT title{ 16, 0, 194, kHeaderHeight };
				::DrawTextW(dc, L"MUSIC PLAYER", -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
				RECT hotkeyHint{ 508, 0, 568, kHeaderHeight };
				::SetTextColor(dc, kSubText);
				::DrawTextW(dc, L"Alt+M 显示/隐藏", -1, &hotkeyHint,
					DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
				if (oldFont) {
					::SelectObject(dc, oldFont);
				}
				::EndPaint(a_window, &paint);
				return 0;
			}
			case WM_CTLCOLORSTATIC:
			case WM_CTLCOLOREDIT:
			case WM_CTLCOLORLISTBOX: {
				HDC dc = reinterpret_cast<HDC>(a_wparam);
				const HWND control = reinterpret_cast<HWND>(a_lparam);
				::SetBkMode(dc, TRANSPARENT);
				if (control == g_vipStatus) {
					::SetTextColor(dc, g_isVip ? kVipGold : kSubText);
				} else if (control == g_hint) {
					// 错误用暖色；歌词用柔和金色，和游戏字幕观感一致。
					::SetTextColor(dc, g_hintIsError ? RGB(240, 169, 140) : RGB(232, 214, 170));
				} else if (control == g_volumeText) {
					::SetTextColor(dc, kAccent);
				} else {
					::SetTextColor(dc, a_message == WM_CTLCOLOREDIT ? kText : kSubText);
				}
				return reinterpret_cast<LRESULT>(g_panelBrush ? g_panelBrush : ::GetStockObject(BLACK_BRUSH));
			}
			case WM_MEASUREITEM: {
				auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(a_lparam);
				if (item && item->CtlType == ODT_LISTBOX) {
					item->itemHeight = 26;
				} else if (item && item->CtlType == ODT_COMBOBOX) {
					item->itemHeight = 26;
				}
				return TRUE;
			}
			case WM_DRAWITEM: {
				auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(a_lparam);
				if (!item) {
					return TRUE;
				}
				if (item->CtlType == ODT_BUTTON) {
					DrawButton(item);
				} else if (item->CtlType == ODT_LISTBOX) {
					DrawListItem(item);
				} else if (item->CtlType == ODT_COMBOBOX && item->hwndItem == g_sourceCombo) {
					const bool selected = (item->itemState & ODS_SELECTED) != 0;
					HBRUSH brush = ::CreateSolidBrush(selected ? kAccent : kPanel);
					::FillRect(item->hDC, &item->rcItem, brush);
					::DeleteObject(brush);
					wchar_t text[128]{};
					::SendMessageW(g_sourceCombo, CB_GETLBTEXT, item->itemID, reinterpret_cast<LPARAM>(text));
					RECT bounds = item->rcItem;
					bounds.left += 8;
					HFONT oldFont = g_font ? static_cast<HFONT>(::SelectObject(item->hDC, g_font)) : nullptr;
					::SetBkMode(item->hDC, TRANSPARENT);
					::SetTextColor(item->hDC, selected ? RGB(255, 255, 255) : kText);
					::DrawTextW(item->hDC, text, -1, &bounds, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
					if (oldFont) {
						::SelectObject(item->hDC, oldFont);
					}
				}
				return TRUE;
			}
			case WM_NCHITTEST: {
				const LRESULT hit = ::DefWindowProcW(a_window, a_message, a_wparam, a_lparam);
				if (hit == HTCLIENT) {
					POINT point{ GET_X_LPARAM(a_lparam), GET_Y_LPARAM(a_lparam) };
					::ScreenToClient(a_window, &point);
					if (point.y >= 0 && point.y < kHeaderHeight &&
						point.x >= 8 && point.x < 194) {
						return HTCAPTION;
					}
				}
				return hit;
			}
			case kAppQuit:
				::DestroyWindow(a_window);
				return 0;
			case WM_DESTROY:
				::KillTimer(a_window, kTimerRefresh);
				::KillTimer(a_window, kTimerHotkeyPoll);
				::KillTimer(a_window, kTimerAlign);
				if (g_hotkeyRegistered) {
					::UnregisterHotKey(a_window, kHotkeyToggle);
					g_hotkeyRegistered = false;
				}
				if (g_panelBrush) {
					::DeleteObject(g_panelBrush);
					g_panelBrush = nullptr;
				}
				if (g_ownedFont && g_font) {
					::DeleteObject(g_font);
				}
				g_font = nullptr;
				::PostQuitMessage(0);
				return 0;
			default:
				return ::DefWindowProcW(a_window, a_message, a_wparam, a_lparam);
			}
		}

		HWND AddButton2(HWND a_parent, const wchar_t* a_text, int a_id, int a_x, int a_y, int a_width)
		{
			return ::CreateWindowExW(0, L"BUTTON", a_text, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
				a_x, a_y, a_width, 28, a_parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(a_id)),
				::GetModuleHandleW(nullptr), nullptr);
		}

		void WindowThread(Options a_options)
		{
			try {
				g_options = a_options;
				const auto instance = ::GetModuleHandleW(nullptr);
				INITCOMMONCONTROLSEX controls{ sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES };
				::InitCommonControlsEx(&controls); // 音量条（msctls_trackbar32）
				WNDCLASSW windowClass{};
				windowClass.lpfnWndProc = &WindowProc;
				windowClass.hInstance = instance;
				windowClass.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
				windowClass.hbrBackground = nullptr;
				windowClass.lpszClassName = kClassName;
				if (!::RegisterClassW(&windowClass)) {
					const auto error = ::GetLastError();
					if (error != ERROR_CLASS_ALREADY_EXISTS) {
						WARN("register companion window class failed: {}", error);
						g_running.store(false);
						return;
					}
				}

			// 游戏主窗口可能晚于插件线程出现：先等它出现，再以它作为 owner 创建面板。
			// owned popup 会永远排在游戏窗口之前，但不会像 WS_EX_TOPMOST 那样全局置顶。
			HWND owner = FindGameWindow();
			for (int attempt = 0; !owner && attempt < 100 && !g_stop.load(); ++attempt) {
				::Sleep(50);
				owner = FindGameWindow();
			}
			g_gameWindow = owner;
			g_window = ::CreateWindowExW(
				WS_EX_LAYERED | WS_EX_TOOLWINDOW,
				kClassName, L"MusicPlayer · 游戏内控制台", WS_POPUP,
				40, 40, kWindowWidth, kWindowHeight, owner, nullptr, instance, nullptr);
			if (!g_window) {
				WARN("create companion window failed: {}", ::GetLastError());
				g_running.store(false);
				return;
			}
			::SetLayeredWindowAttributes(g_window, 0, kWindowAlpha, LWA_ALPHA);
			HRGN region = ::CreateRoundRectRgn(0, 0, kWindowWidth + 1, kWindowHeight + 1, 24, 24);
			if (region) {
				::SetWindowRgn(g_window, region, TRUE);
			}
			g_running.store(true);
			INFO("companion panel window created (showOnStart={}, owned={})",
				g_options.showOnStart, owner != nullptr);
			// 启动即对齐游戏客户区；之后由 kTimerAlign 持续跟踪 owner 变化。
			g_gameAligned = false;
			AlignToGameWindow();
			::SetTimer(g_window, kTimerAlign, 500, nullptr);
				if (g_options.showOnStart) {
					::ShowWindow(g_window, SW_SHOWNOACTIVATE);
				}
				::UpdateWindow(g_window);
				Refresh();

				MSG message{};
				while (!g_stop.load() && ::GetMessageW(&message, nullptr, 0, 0) > 0) {
					::TranslateMessage(&message);
					::DispatchMessageW(&message);
				}
				::PostMessageW(g_window, kAppQuit, 0, 0);
				while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
					::TranslateMessage(&message);
					::DispatchMessageW(&message);
				}
			} catch (const std::exception& error) {
				WARN("companion window thread aborted: {}", error.what());
			} catch (...) {
				WARN("companion window thread aborted by unknown exception");
			}
			g_running.store(false);
		}
	}

	void Start(const Options& a_options)
	{
		if (g_thread.joinable()) {
			return;
		}
		g_stop.store(false);
		g_thread = std::thread{ &WindowThread, a_options };
	}

	void Stop()
	{
		if (!g_thread.joinable()) {
			return;
		}
		g_stop.store(true);
		if (g_window) {
			::PostMessageW(g_window, kAppQuit, 0, 0);
		}
		g_thread.join();
		g_window = nullptr;
	}

	bool IsRunning()
	{
		return g_running.load();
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
}
