#include "BanList.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "../../serialization/Json.h"
#include "../NetErrors.h"
#include "../crypto/PrivateFile.h"

namespace bird {
namespace {

std::string textField(const JsonValue& entry, const char* key) {
	const JsonValue* value = entry.find(key);
	if (value == nullptr) return "";
	if (!value->isString()) throw std::invalid_argument(std::string(key) + " must be a string");
	return value->asString();
}

Ban parseBan(const JsonValue& entry) {
	if (!entry.isObject()) throw std::invalid_argument("every ban must be an object");
	Ban ban;
	ban.playerId = textField(entry, "playerId");
	ban.address = textField(entry, "address");
	ban.name = textField(entry, "name");
	ban.reason = textField(entry, "reason");
	if (const JsonValue* until = entry.find("until")) {
		const double seconds = until->isNumber() ? until->asDouble() : -1.0;
		// Beyond 2^53, a double no longer holds every whole second.
		if (!(seconds >= 0.0) || seconds > 9007199254740992.0) {
			throw std::invalid_argument("until must be a time in seconds");
		}
		ban.until = static_cast<int64_t>(seconds);
	}
	if (ban.playerId.empty() && ban.address.empty()) {
		throw std::invalid_argument("a ban names neither playerId nor address");
	}
	return ban;
}

bool ended(const Ban& ban, int64_t nowSeconds) {
	return ban.until != 0 && ban.until <= nowSeconds;
}

}  // namespace

BanList::BanList(std::string path) : m_path(std::move(path)) {
	if (!m_path.empty() && std::filesystem::exists(m_path)) load();
}

void BanList::load() {
	std::ifstream input(m_path, std::ios::binary);
	std::ostringstream text;
	text << input.rdbuf();
	if (!input) throw NetError("BanList: cannot read " + m_path);
	std::string error;
	const std::optional<JsonValue> document = JsonValue::parse(text.str(), &error);
	try {
		if (!document) throw std::invalid_argument(error);
		if (!document->isArray()) throw std::invalid_argument("expected a list");
		for (const JsonValue& entry : document->asArray()) m_bans.push_back(parseBan(entry));
	} catch (const std::invalid_argument& problem) {
		throw NetError("BanList: malformed file " + m_path + ": " + problem.what());
	}
}

void BanList::save() const {
	if (m_path.empty()) return;
	JsonValue document = JsonValue::array();
	for (const Ban& ban : m_bans) {
		JsonValue entry = JsonValue::object();
		entry.set("playerId", ban.playerId);
		entry.set("address", ban.address);
		entry.set("name", ban.name);
		entry.set("reason", ban.reason);
		entry.set("until", ban.until);
		document.pushBack(std::move(entry));
	}
	const std::string text = document.dump(2);
	// Replacing the file in one step keeps the old list if writing fails.
	const std::string temporary = m_path + ".tmp";
	std::error_code error;
	std::filesystem::remove(temporary, error);	// left behind by a crash
	std::optional<PrivateFile> file =
			PrivateFile::create(temporary, PrivateAccess::OwnerAndAdministrators);
	if (!file) throw NetError("BanList: cannot write " + temporary);
	try {
		file->write(text.data(), text.size());
	} catch (...) {
		file->discard();
		throw;
	}
	file.reset();
	std::filesystem::rename(temporary, m_path, error);
	if (error) throw NetError("BanList: cannot replace " + m_path);
}

std::optional<Ban> BanList::find(
		const std::string& playerId, const NetEndpoint& from, int64_t nowSeconds) const {
	const std::string address = addressOf(from);
	const auto ban = std::find_if(m_bans.begin(), m_bans.end(), [&](const Ban& candidate) {
		return !ended(candidate, nowSeconds) &&
			   ((!candidate.playerId.empty() && candidate.playerId == playerId) ||
					   candidate.address == address);
	});
	if (ban == m_bans.end()) return std::nullopt;
	return *ban;
}

void BanList::add(const Ban& ban, int64_t nowSeconds) {
	if (ban.playerId.empty() && ban.address.empty()) {
		throw std::invalid_argument("BanList: a ban needs a player or an address");
	}
	m_bans.erase(
			std::remove_if(m_bans.begin(), m_bans.end(),
					[&](const Ban& other) {
						return ended(other, nowSeconds) ||
							   (other.playerId == ban.playerId && other.address == ban.address);
					}),
			m_bans.end());
	m_bans.push_back(ban);
	save();
}

bool BanList::remove(const std::string& playerIdOrAddress) {
	if (playerIdOrAddress.empty()) return false;
	const auto kept = std::remove_if(m_bans.begin(), m_bans.end(), [&](const Ban& ban) {
		return ban.playerId == playerIdOrAddress || ban.address == playerIdOrAddress;
	});
	if (kept == m_bans.end()) return false;
	m_bans.erase(kept, m_bans.end());
	save();
	return true;
}

std::string BanList::addressOf(const NetEndpoint& endpoint) {
	NetEndpoint network = endpoint;
	network.port = 0;
	const bool single = endpoint.isIPv4();
	if (!single) std::fill(network.address.begin() + 8, network.address.end(), uint8_t{0});
	const std::string text = network.toString();  // "a.b.c.d:0" or "[v6]:0"
	return single ? text.substr(0, text.size() - 2) : text.substr(1, text.size() - 4) + "/64";
}

}  // namespace bird
