#include "BridgeClient.h"

#include "PCH.h"

namespace MusicPlayer::BridgeClient
{
	namespace
	{
		constexpr int    kHotkeyCount = 6;
		constexpr int    kVk[kHotkeyCount] = { VK_HOME, VK_END, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN };
		constexpr auto   kCommandForHotkey = std::array<Protocol::Command, kHotkeyCount>{
			Protocol::Command::Toggle, Protocol::Command::Stop, Protocol::Command::Prev,
			Protocol::Command::Next, Protocol::Command::Volume, Protocol::Command::Volume
		};
		constexpr DWORD  kSocketTimeoutMs = 300;

		bool IsDown(int a_vk)
		{
			return (::GetAsyncKeyState(a_vk) & 0x8000) != 0;
		}

		bool ModifierDown()
		{
			return IsDown(VK_CONTROL) && IsDown(VK_MENU);
		}
	}

	Client::~Client()
	{
		Stop();
	}

	void Client::Start(const Options& a_options)
	{
		if (m_thread.joinable()) {
			return;
		}
		m_options = a_options;
		m_stop.store(false);
		m_thread = std::thread{ [this] { Run(); } };
	}

	void Client::Stop()
	{
		m_stop.store(true);
		if (m_socket != INVALID_SOCKET) {
			::shutdown(m_socket, SD_BOTH);
			::closesocket(m_socket);
			m_socket = INVALID_SOCKET;
		}
		if (m_thread.joinable()) {
			m_thread.join();
		}
		m_connected.store(false);
	}

	void Client::DetachOnExit()
	{
		m_stop.store(true);
		m_connected.store(false);
		// 不碰 socket、不 join：DllMain 持 loader lock，任何阻塞都可能死锁。
		// detach 后线程靠 m_stop 与 recv 超时自行退出；进程正在退出，无需等待。
		if (m_thread.joinable()) {
			m_thread.detach();
		}
	}

	void Client::Send(Protocol::Command a_command, std::string_view a_arg)
	{
		{
			std::lock_guard lock{ m_mutex };
			m_outbox.push(Protocol::MakeMessage(a_command, a_arg));
		}
		++m_stats.commands;
	}

	Stats Client::GetStats() const
	{
		auto result = m_stats;
		result.connected = m_connected.load();
		return result;
	}

	bool Client::Connect()
	{
		WSADATA data{};
		if (::WSAStartup(MAKEWORD(2, 2), &data) != 0) {
			return false;
		}

		m_socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (m_socket == INVALID_SOCKET) {
			::WSACleanup();
			return false;
		}

		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = ::htons(m_options.port);
		::InetPtonA(AF_INET, m_options.host.c_str(), &address.sin_addr);

		const DWORD timeout = kSocketTimeoutMs;
		::setsockopt(m_socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
		::setsockopt(m_socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

		if (::connect(m_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
			::closesocket(m_socket);
			m_socket = INVALID_SOCKET;
			::WSACleanup();
			return false;
		}

		++m_stats.connects;
		m_connected.store(true);
		m_incoming.clear();
		Send(Protocol::Command::Hello);
		INFO("bridge connected: {}:{}", m_options.host, m_options.port);
		return true;
	}

	void Client::PollHotkeys()
	{
		if (!m_options.hotkeys) {
			return;
		}
		const bool modifier = ModifierDown();
		for (int i = 0; i < kHotkeyCount; ++i) {
			const bool down = modifier && IsDown(kVk[i]);
			if (down && !m_prevKeys[i]) {
				if (kVk[i] == VK_UP) {
					Send(Protocol::Command::Volume, "0.05");
				} else if (kVk[i] == VK_DOWN) {
					Send(Protocol::Command::Volume, "-0.05");
				} else {
					Send(kCommandForHotkey[i]);
				}
			}
			m_prevKeys[i] = down;
		}
	}

	void Client::Pump()
	{
		std::array<char, 4096> buffer{};
		const auto received = ::recv(m_socket, buffer.data(), static_cast<int>(buffer.size()), 0);
		if (received > 0) {
			m_incoming.append(buffer.data(), static_cast<std::size_t>(received));
			std::size_t newline = 0;
			while ((newline = m_incoming.find('\n')) != std::string::npos) {
				const auto line = m_incoming.substr(0, newline);
				m_incoming.erase(0, newline + 1);
				if (line.empty() || line.back() == '\r') {
					if (!line.empty()) {
						const auto trimmed = line.substr(0, line.size() - 1);
						if (auto status = Protocol::ParseStatus(trimmed)) {
							++m_stats.statuses;
							if (m_options.onStatus) {
								m_options.onStatus(*status);
							}
						} else {
							++m_stats.badLines;
						}
					}
					continue;
				}
				std::string error;
				if (auto status = Protocol::ParseStatus(line, &error)) {
					++m_stats.statuses;
					if (m_options.onStatus) {
						m_options.onStatus(*status);
					}
				} else {
					++m_stats.badLines;
					WARN("bad bridge line: {}", error);
				}
			}
		} else if (received == 0) {
			// 服务端关闭
			m_connected.store(false);
			return;
		}

		std::string next;
		{
			std::lock_guard lock{ m_mutex };
			if (!m_outbox.empty()) {
				next = std::move(m_outbox.front());
				m_outbox.pop();
			}
		}
		if (!next.empty()) {
			next.push_back('\n');
			::send(m_socket, next.data(), static_cast<int>(next.size()), 0);
		}

		PollHotkeys();
	}

	void Client::Run()
	{
		try {
			while (!m_stop.load()) {
				if (!Connect()) {
					++m_stats.reconnects;
					std::this_thread::sleep_for(std::chrono::milliseconds{ 1000 });
					continue;
				}

				while (!m_stop.load() && m_connected.load()) {
					Pump();
					std::this_thread::sleep_for(std::chrono::milliseconds{ 50 });
				}

				::closesocket(m_socket);
				m_socket = INVALID_SOCKET;
				::WSACleanup();
				m_connected.store(false);
				if (!m_stop.load()) {
					++m_stats.reconnects;
					std::this_thread::sleep_for(std::chrono::milliseconds{ 1000 });
				}
			}
		} catch (const std::exception& error) {
			WARN("bridge client thread aborted: {}", error.what());
		} catch (...) {
			WARN("bridge client thread aborted by unknown exception");
		}
		m_connected.store(false);
	}
}
