#pragma once

#include "Protocol.h"

#include <winsock2.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>

namespace MusicPlayer::BridgeClient
{
	struct Options
	{
		std::string  host = "127.0.0.1";
		std::uint16_t port = 17321;
		bool         hotkeys = true;
		std::function<void(const Protocol::Status&)> onStatus;
	};

	struct Stats
	{
		std::uint64_t connects   = 0;
		std::uint64_t reconnects = 0;
		std::uint64_t statuses   = 0;
		std::uint64_t commands   = 0;
		std::uint64_t badLines   = 0;
		bool          connected  = false;
	};

	class Client
	{
	public:
		~Client();

		void Start(const Options& a_options);
		void Stop();
		// DllMain 卸载时调用：只置停止标志并 detach，不 join（loader lock 下 join 会死锁）。
		void DetachOnExit();
		void Send(Protocol::Command a_command, std::string_view a_arg = {});
		Stats GetStats() const;

	private:
		void Run();
		bool Connect();
		void Pump();
		void PollHotkeys();

		Options                   m_options;
		std::thread               m_thread;
		std::atomic<bool>         m_stop{ false };
		std::atomic<bool>         m_connected{ false };
		SOCKET                    m_socket = INVALID_SOCKET;
		mutable std::mutex        m_mutex;
		std::queue<std::string>   m_outbox;
		Stats                     m_stats;
		std::array<bool, 6>       m_prevKeys{};
		std::string               m_incoming;
	};
}
