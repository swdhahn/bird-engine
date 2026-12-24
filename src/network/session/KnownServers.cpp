#include "KnownServers.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <utility>

#include "../NetErrors.h"

namespace bird {

KnownServers::KnownServers(std::string path) : m_path(std::move(path)) {
	if (m_path.empty()) return;
	std::ifstream input(m_path);
	std::string address;
	std::string fingerprint;
	while (input >> address) {
		// Ignoring a damaged entry would silently trust the next impostor.
		try {
			if (!(input >> fingerprint)) throw std::invalid_argument("missing fingerprint");
			m_keys[address] = parseFingerprint(fingerprint);
		} catch (const std::invalid_argument&) {
			throw NetCryptoError("KnownServers: malformed file " + m_path);
		}
	}
}

std::optional<ServerPublicKey> KnownServers::find(const std::string& address) const {
	const auto entry = m_keys.find(address);
	if (entry == m_keys.end()) return std::nullopt;
	return entry->second;
}

void KnownServers::remember(const std::string& address, const ServerPublicKey& key) {
	m_keys[address] = key;
	if (m_path.empty()) return;
	// Replacing the file in one step keeps the old list if writing fails.
	const std::string temporary = m_path + ".tmp";
	{
		std::ofstream output(temporary, std::ios::trunc);
		for (const auto& [known, value] : m_keys)
			output << known << ' ' << toFingerprint(value) << '\n';
		output.close();
		if (!output) throw NetCryptoError("KnownServers: cannot write " + temporary);
	}
	std::error_code error;
	std::filesystem::rename(temporary, m_path, error);
	if (error) throw NetCryptoError("KnownServers: cannot replace " + m_path);
}

}  // namespace bird
