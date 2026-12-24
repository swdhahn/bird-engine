#include "KnownServers.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <utility>

#include "../NetErrors.h"
#include "FileLock.h"

namespace bird {
namespace {

/**
 * Repeats a file operation for up to half a second. On Windows, another copy of
 * the game or a virus scanner may hold the file for a moment.
 * @return Whether the operation succeeded.
 */
template <typename Operation>
bool persist(const Operation& operation) {
	for (int attempt = 0; attempt < 100; attempt++) {
		if (operation()) return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	return false;
}

}  // namespace

KnownServers::KnownServers(std::string path) : m_path(std::move(path)) {
	if (!m_path.empty()) m_keys = load();
}

KnownServers::Keys KnownServers::load() const {
	Keys keys;
	std::ifstream input;
	const bool settled = persist([&] {
		input.open(m_path);
		if (input.is_open()) return true;
		std::error_code error;
		return std::filesystem::status(m_path, error).type() ==
			   std::filesystem::file_type::not_found;
	});
	// Taking an unreadable list for an empty one would erase it.
	if (!settled) throw NetCryptoError("KnownServers: cannot read " + m_path);
	std::string address;
	std::string fingerprint;
	while (input >> address) {
		// Ignoring a damaged entry would silently trust the next impostor.
		try {
			if (!(input >> fingerprint)) throw std::invalid_argument("missing fingerprint");
			keys[address] = parseFingerprint(fingerprint);
		} catch (const std::invalid_argument&) {
			throw NetCryptoError("KnownServers: malformed file " + m_path);
		}
	}
	return keys;
}

std::optional<ServerPublicKey> KnownServers::find(const std::string& address) const {
	const auto entry = m_keys.find(address);
	if (entry == m_keys.end()) return std::nullopt;
	return entry->second;
}

void KnownServers::remember(const std::string& address, const ServerPublicKey& key) {
	if (m_path.empty()) {
		m_keys[address] = key;
		return;
	}
	const FileLock turn(m_path);
	// Another copy of the game may have added servers since this one read the list.
	Keys keys = load();
	const auto saved = keys.find(address);
	if (saved != keys.end() && saved->second != key && find(address) != saved->second) {
		throw NetCryptoError("KnownServers: another program saved a different key for " + address);
	}
	keys[address] = key;
	// Replacing the file in one step keeps the old list if writing fails.
	const std::string temporary = m_path + ".tmp";
	{
		std::ofstream output;
		persist([&] {
			output.open(temporary, std::ios::trunc);
			return output.is_open();
		});
		for (const auto& [known, value] : keys)
			output << known << ' ' << toFingerprint(value) << '\n';
		output.close();
		if (!output) throw NetCryptoError("KnownServers: cannot write " + temporary);
	}
	const bool replaced = persist([&] {
		std::error_code error;
		std::filesystem::rename(temporary, m_path, error);
		return !error;
	});
	if (!replaced) throw NetCryptoError("KnownServers: cannot replace " + m_path);
	m_keys = std::move(keys);
}

}  // namespace bird
