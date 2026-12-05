#include "BridgeLauncher.h"

#include "PCH.h"

namespace MusicPlayer::BridgeLauncher
{
	namespace
	{
		std::atomic<std::uintptr_t> g_activeProcess{ 0 };

		std::wstring ToWide(std::string_view a_text)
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

		bool Exists(const std::wstring& a_path)
		{
			if (a_path.empty()) {
				return false;
			}
			std::error_code ec;
			return std::filesystem::exists(std::filesystem::path{ a_path }, ec) && !ec;
		}

		std::wstring SearchOnPath(const wchar_t* a_name)
		{
			wchar_t buffer[MAX_PATH]{};
			const auto length = ::SearchPathW(nullptr, a_name, nullptr, MAX_PATH, buffer, nullptr);
			if (length == 0 || length >= MAX_PATH) {
				return {};
			}
			const std::wstring path{ buffer, length };
			return Exists(path) ? path : std::wstring{};
		}

		std::wstring FindWorkBuddyPython()
		{
			wchar_t profile[MAX_PATH]{};
			if (!::GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH)) {
				return {};
			}
			const auto versions = std::filesystem::path{ profile } / ".workbuddy" / "binaries" / "python" / "versions";
			std::error_code ec;
			if (!std::filesystem::is_directory(versions, ec)) {
				return {};
			}
			std::vector<std::filesystem::path> candidates;
			for (const auto& entry : std::filesystem::directory_iterator{ versions, ec }) {
				if (entry.is_directory(ec)) {
					candidates.push_back(entry.path());
				}
			}
			std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
				return a.filename() > b.filename();
			});
			for (const auto& dir : candidates) {
				const auto exe = dir / "pythonw.exe";
				if (std::filesystem::is_regular_file(exe, ec)) {
					return exe.wstring();
				}
			}
			return {};
		}

		std::wstring ResolvePython(const std::string& a_explicit)
		{
			const auto explicitPath = ToWide(a_explicit);
			if (Exists(explicitPath)) {
				return explicitPath;
			}

			// pythonw.exe 不弹控制台；找不到时退回 PATH 上的 python.exe。
			if (auto found = SearchOnPath(L"pythonw.exe"); !found.empty()) {
				return found;
			}
			if (auto python = SearchOnPath(L"python.exe"); !python.empty()) {
				auto sibling = std::filesystem::path{ python }.parent_path() / "pythonw.exe";
				std::error_code ec;
				if (std::filesystem::exists(sibling, ec) && !ec) {
					return sibling.wstring();
				}
				return python;
			}
			return FindWorkBuddyPython();
		}

		bool PortOpen(const std::string& a_host, std::uint16_t a_port)
		{
			WSADATA data{};
			if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
				return false;
			}
			const auto socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (socket == INVALID_SOCKET) {
				::WSACleanup();
				return false;
			}
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_port = ::htons(a_port);
			::InetPtonA(AF_INET, a_host.c_str(), &address.sin_addr);
			const DWORD timeout = 150;
			::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
			const bool open = ::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
			::closesocket(socket);
			::WSACleanup();
			return open;
		}

		// 随 mod 分发的 Python 运行时优先，玩家机器不需要安装 Python。
		std::wstring ResolveBundledPython(const std::filesystem::path& a_script)
		{
			const auto bundled = a_script.parent_path() / "runtime" / "pythonw.exe";
			std::error_code ec;
			return std::filesystem::is_regular_file(bundled, ec) && !ec
				? bundled.wstring()
				: std::wstring{};
		}
	}

	std::filesystem::path ScriptPathFromModule(const std::filesystem::path& a_module)
	{
		return a_module.parent_path() / "bridge" / "bridge.py";
	}

	std::wstring BuildCommandLine(const std::wstring& a_python, const std::filesystem::path& a_script)
	{
		auto safePython = a_python;
		std::replace(safePython.begin(), safePython.end(), L'"', L'\'');
		auto script = a_script.wstring();
		std::replace(script.begin(), script.end(), L'"', L'\'');
		return std::format(L"\"{}\" \"{}\"", safePython, script);
	}

	bool Start(const Options& a_options)
	{
		if (PortOpen(a_options.host, a_options.port)) {
			INFO("bridge already listening on {}:{}; reuse it", a_options.host, a_options.port);
			return false;
		}
		const auto script = a_options.script;
		std::error_code ec;
		if (!std::filesystem::is_regular_file(script, ec)) {
			WARN("bridge script not found: {}", script.string());
			return false;
		}
		auto python = ResolveBundledPython(script);
		if (python.empty()) {
			python = ResolvePython(a_options.python);
			INFO("bundled python runtime not found; fallback to configured/system python");
		}
		if (python.empty()) {
			WARN("python interpreter not found; set bridge_python in cfg");
			return false;
		}

		auto command = BuildCommandLine(python, script);
		std::wstring mutableCommand{ command };
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		startup.dwFlags = STARTF_USESHOWWINDOW;
		startup.wShowWindow = SW_HIDE;
		PROCESS_INFORMATION process{};
		constexpr DWORD flags = CREATE_NO_WINDOW | DETACHED_PROCESS;
		const BOOL created = ::CreateProcessW(
			python.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE, flags,
			nullptr, script.parent_path().wstring().c_str(), &startup, &process);
		if (!created) {
			WARN("CreateProcessW failed: {}", ::GetLastError());
			return false;
		}
		::CloseHandle(process.hThread);
		const auto previous = g_activeProcess.exchange(reinterpret_cast<std::uintptr_t>(process.hProcess));
		if (previous != 0) {
			::CloseHandle(reinterpret_cast<HANDLE>(previous));
		}
		INFO("bridge started: pid={} script={}", process.dwProcessId, script.string());
		return true;
	}

	void TerminateActiveOnDetach()
	{
		const auto handle = g_activeProcess.exchange(0);
		if (handle == 0 || handle == reinterpret_cast<std::uintptr_t>(INVALID_HANDLE_VALUE)) {
			return;
		}
		::TerminateProcess(reinterpret_cast<HANDLE>(handle), 0);
		::CloseHandle(reinterpret_cast<HANDLE>(handle));
	}

	void SetActiveProcessForTest(std::uintptr_t a_handle)
	{
		g_activeProcess.store(a_handle);
	}

	std::uintptr_t ActiveProcessForTest()
	{
		return g_activeProcess.load();
	}
}
