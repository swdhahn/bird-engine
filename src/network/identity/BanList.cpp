#include "BanList.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "PrivateList.h"

namespace bird {
namespace {

Ban parseBan(const JsonValue& entry) {
	Ban ban;
	ban.playerId = privateList::textField(entry, "playerId");
	ban.address = privateList::textField(entry, "address");
	ban.name = privateList::textField(entry, "name");
	ban.reason = privateList::textField(entry, "reason");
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
	privateList::load(
			m_path, [this](const JsonValue& entry) { m_bans.push_back(parseBan(entry)); });
}

void BanList::save() const {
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
	privateList::save(m_path, document);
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
