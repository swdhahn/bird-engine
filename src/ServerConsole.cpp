#include "ServerConsole.h"

#include <charconv>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "network/NetworkSystem.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace bird {
namespace {

constexpr size_t kMaxLineBytes = 1024;
constexpr size_t kMaxLinesWaiting = 64;

constexpr const char* kHelp =
		"players                      who is present\n"
		"kick <id> [reason]           remove a player\n"
		"ban <id> [time] [reason]     refuse a player, for 30m, 12h, 7d, or for ever\n"
		"banip <id> [time] [reason]   likewise, together with the network address\n"
		"bans                         who is banned\n"
		"unban <player id | address>  lift a ban\n"
		"allow <player id> [name]     put a player on the whitelist\n"
		"disallow <player id>         take a player off the whitelist\n"
		"allowed                      who is on the whitelist\n"
		"level <name>                 move everybody to a level\n"
		"say <text>                   show a notice to everybody\n"
		"stop                         end the server";

/**
 * Reads whatever standard input offers, without the C library: a thread that
 * waits inside the latter would block the end of the program.
 * @return Bytes read; 0 or less at the end.
 */
int readInput(char* buffer, int capacity) {
#if defined(_WIN32)
	DWORD count = 0;
	const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
	if (input == nullptr || input == INVALID_HANDLE_VALUE) return 0;
	return ReadFile(input, buffer, static_cast<DWORD>(capacity), &count, nullptr)
				   ? static_cast<int>(count)
				   : 0;
#else
	return static_cast<int>(::read(STDIN_FILENO, buffer, static_cast<size_t>(capacity)));
#endif
}

template <typename Number>
bool parseNumber(const std::string& text, Number& out) {
	const char* end = text.data() + text.size();
	const auto [stopped, error] = std::from_chars(text.data(), end, out);
	return error == std::errc() && stopped == end;
}

/** Seconds meant by `30m`, `12h`, or `7d`. */
bool parseDuration(const std::string& text, int64_t& seconds) {
	if (text.size() < 2) return false;
	const int64_t unit = text.back() == 'm'	  ? 60
						 : text.back() == 'h' ? 3600
						 : text.back() == 'd' ? 86400
											  : 0;
	int32_t amount = 0;
	if (unit == 0 || !parseNumber(text.substr(0, text.size() - 1), amount) || amount <= 0) {
		return false;
	}
	seconds = amount * unit;
	return true;
}

std::string word(std::istringstream& line) {
	std::string text;
	line >> text;
	return text;
}

std::string remainder(std::istringstream& line) {
	std::string text;
	std::getline(line >> std::ws, text);
	return text;
}

std::string needed(std::string text, const char* what) {
	if (text.empty()) throw std::invalid_argument(std::string("name ") + what);
	return text;
}

/** A player who is present, other than the host. */
uint32_t playerFrom(std::istringstream& line, const NetSession& session) {
	uint32_t id = 0;
	if (!parseNumber(word(line), id) || id == kHostPeerId || session.roster().count(id) == 0) {
		throw std::invalid_argument("name the number of a player; see players");
	}
	return id;
}

std::string describePlayers(const NetSession& session) {
	std::ostringstream text;
	text << session.roster().size() << " of " << session.settings().maxPlayers << " players";
	for (const auto& [id, name] : session.roster()) {
		text << "\n" << id << "  " << name << "  ";
		const std::string identity = session.playerId(id);
		text << (identity.empty() ? "guest" : identity) << "  ";
		if (const auto stats = session.stats(id)) {
			text << static_cast<int>(stats->rttSeconds * 1000.0) << " ms";
		} else {
			text << "connection lost";
		}
	}
	return text.str();
}

std::string describeBans(const NetSession& session) {
	if (session.bans().empty()) return "nobody is banned";
	std::ostringstream text;
	for (const Ban& ban : session.bans()) {
		if (text.tellp() > 0) text << "\n";
		text << ban.name;
		for (const std::string& detail : {ban.playerId, ban.address, ban.reason}) {
			if (!detail.empty()) text << "  " << detail;
		}
	}
	return text.str();
}

std::string describeAllowed(const NetSession& session) {
	std::ostringstream text;
	text << (session.settings().whitelist ? "the whitelist is in force"
										  : "the whitelist is off; everybody may join");
	for (const WhitelistEntry& entry : session.allowed()) {
		text << "\n" << entry.playerId << "  " << entry.name;
	}
	return text.str();
}

}  // namespace

struct ServerConsole::Input {
	std::mutex mutex;
	std::vector<std::string> lines;
};

ServerConsole::ServerConsole(NetworkSystem& network, std::function<void()> stop)
	: m_network(network), m_stop(std::move(stop)) {}

void ServerConsole::open() {
	if (m_input) return;
	m_input = std::make_shared<Input>();
	// Detached, because no portable way exists to interrupt the wait for a line.
	std::thread([input = m_input] {
		std::string line;
		char buffer[256];
		for (int count = 0; (count = readInput(buffer, sizeof(buffer))) > 0;) {
			for (int index = 0; index < count; index++) {
				if (buffer[index] != '\n') {
					if (buffer[index] != '\r' && line.size() < kMaxLineBytes) line += buffer[index];
					continue;
				}
				const std::lock_guard<std::mutex> lock(input->mutex);
				if (input->lines.size() < kMaxLinesWaiting) input->lines.push_back(line);
				line.clear();
			}
		}
	}).detach();
}

void ServerConsole::update() {
	if (!m_input) return;
	std::vector<std::string> lines;
	{
		const std::lock_guard<std::mutex> lock(m_input->mutex);
		lines.swap(m_input->lines);
	}
	for (const std::string& line : lines) {
		const std::string answer = execute(line);
		if (!answer.empty()) std::cout << answer << std::endl;
	}
}

std::string ServerConsole::execute(const std::string& text) {
	NetSession& session = m_network.session();
	std::istringstream line(text);
	const std::string command = word(line);
	try {
		if (command.empty()) return "";
		if (command == "help") return kHelp;
		if (command == "players") return describePlayers(session);
		if (command == "bans") return describeBans(session);
		if (command == "kick") {
			const uint32_t id = playerFrom(line, session);
			const std::string reason = remainder(line);
			session.kick(id, reason.empty() ? "removed by the server" : reason);
			return "removed";
		}
		if (command == "ban" || command == "banip") {
			const uint32_t id = playerFrom(line, session);
			std::string reason = remainder(line);
			int64_t seconds = 0;
			const size_t space = reason.find(' ');
			if (parseDuration(reason.substr(0, space), seconds)) {
				reason = space == std::string::npos ? "" : reason.substr(space + 1);
			}
			session.ban(id, reason, seconds, command == "banip");
			return "banned";
		}
		if (command == "unban") {
			const std::string who = needed(word(line), "a player id or an address; see bans");
			return session.unban(who) ? "ban lifted" : "nobody is banned under that name";
		}
		if (command == "allowed") return describeAllowed(session);
		if (command == "allow") {
			const std::string who = needed(word(line), "a player id; the log shows refused ones");
			session.allow(who, remainder(line));
			return "allowed";
		}
		if (command == "disallow") {
			const std::string who = needed(word(line), "a player id; see allowed");
			return session.disallow(who) ? "no longer allowed" : "nobody is allowed under that id";
		}
		if (command == "level") {
			m_network.levels().change(needed(remainder(line), "a level"));
			return "changing the level";
		}
		if (command == "say") {
			session.announce(needed(remainder(line), "a text"));
			return "";
		}
		if (command == "stop") {
			m_stop();
			return "stopping";
		}
		return "unknown command '" + command + "'; try help";
	} catch (const std::exception& error) {
		return error.what();
	}
}

}  // namespace bird
