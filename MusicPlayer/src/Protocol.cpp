#include "Protocol.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <stdexcept>

namespace MusicPlayer::Protocol
{
	using json = nlohmann::json;
	using namespace std::literals;

	namespace
	{
		constexpr std::array<std::string_view, 9> kCommandNames{
			"hello", "toggle", "next", "prev", "pause", "stop", "volume", "pos", "mode"
		};
	}

	std::string_view ToString(Command a_command)
	{
		const auto index = static_cast<std::size_t>(a_command);
		return index < kCommandNames.size() ? kCommandNames[index] : "unknown"sv;
	}

	std::optional<Command> ParseCommand(std::string_view a_text)
	{
		for (std::size_t i = 0; i < kCommandNames.size(); ++i) {
			if (a_text == kCommandNames[i]) {
				return static_cast<Command>(i);
			}
		}
		return std::nullopt;
	}

	std::string MakeMessage(Command a_command, std::string_view a_arg)
	{
		json message;
		message["t"] = "cmd";
		message["cmd"] = std::string{ ToString(a_command) };
		if (!a_arg.empty()) {
			message["arg"] = std::string{ a_arg };
		}
		return message.dump();
	}

	std::string MakeStatus(const Status& a_status)
	{
		json message;
		message["t"] = "status";
		switch (a_status.state) {
		case State::Playing: message["state"] = "playing"; break;
		case State::Paused:  message["state"] = "paused";  break;
		default:             message["state"] = "stopped"; break;
		}
		message["title"] = a_status.title;
		message["artist"] = a_status.artist;
		message["source"] = a_status.source;
		message["id"] = a_status.id;
		message["path"] = a_status.path;
		message["pos_ms"] = a_status.posMs;
		message["duration_ms"] = a_status.durationMs;
		message["volume"] = a_status.volume;
		message["hint"] = a_status.hint;
		message["error"] = a_status.error;
		message["lyric"] = a_status.lyric;
		message["lyric_progress"] = a_status.lyricProgress;
		message["play_mode"] = a_status.playMode;
		message["settings"] = {
			{ "mute_game_music", a_status.muteGameMusic },
			{ "lyric_subtitle", a_status.lyricSubtitle },
			{ "lyric_position", a_status.lyricPosition },
			{ "lyric_color", a_status.lyricColor },
			{ "lyric_karaoke", a_status.lyricKaraoke },
		};
		return message.dump();
	}

	std::optional<Status> ParseStatus(std::string_view a_line, std::string* a_error)
	{
		try {
			const auto message = json::parse(a_line.begin(), a_line.end());
			if (!message.is_object() || !message.contains("t") || message.at("t") != "status") {
				if (a_error) { *a_error = "not a status message"; }
				return std::nullopt;
			}

			Status status;
			const auto state = message.value("state", std::string{ "stopped" });
			if (state == "playing") {
				status.state = State::Playing;
			} else if (state == "paused") {
				status.state = State::Paused;
			} else if (state != "stopped") {
				if (a_error) { *a_error = std::format("unknown state: {}", state); }
				return std::nullopt;
			}

			status.title = message.value("title", std::string{});
			status.artist = message.value("artist", std::string{});
			status.source = message.value("source", std::string{});
			status.id = message.value("id", std::string{});
			status.path = message.value("path", std::string{});
			status.posMs = message.value("pos_ms", std::uint64_t{ 0 });
			status.durationMs = message.value("duration_ms", std::uint64_t{ 0 });
			if (message.contains("volume") && message["volume"].is_number()) {
				const double raw = message["volume"].get<double>();
				status.volume = static_cast<float>((std::max)(0.0, (std::min)(1.0, raw)));
			}
			status.hint = message.value("hint", std::string{});
			status.error = message.value("error", std::string{});
			status.lyric = message.value("lyric", std::string{});
			if (message.contains("lyric_progress") && message["lyric_progress"].is_number()) {
				const double raw = message["lyric_progress"].get<double>();
				status.lyricProgress = static_cast<float>((std::max)(0.0, (std::min)(1.0, raw)));
			}
			const auto mode = message.value("play_mode", std::string{ "sequence" });
			status.playMode = (mode == "shuffle" || mode == "loop") ? mode : std::string{ "sequence" };
			if (message.contains("settings") && message["settings"].is_object()) {
				const auto& settings = message["settings"];
				status.muteGameMusic = settings.value("mute_game_music", true);
				status.lyricSubtitle = settings.value("lyric_subtitle", true);
				status.lyricPosition = settings.value("lyric_position", std::string{ "top" });
				status.lyricKaraoke = settings.value("lyric_karaoke", false);
				status.lyricColor = settings.value("lyric_color", std::string{ "F0E8D6" });
			}
			return status;
		} catch (const std::exception& e) {
			if (a_error) { *a_error = e.what(); }
			return std::nullopt;
		}
	}
}
