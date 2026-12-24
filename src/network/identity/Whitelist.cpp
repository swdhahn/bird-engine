#include "Whitelist.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "../../util/Utf8.h"
#include "IdentityProvider.h"
#include "PrivateList.h"

namespace bird {
namespace {

constexpr size_t kMaxTextBytes = 2 * IdentityProvider::kMaxIdBytes;

void requireValid(const WhitelistEntry& entry) {
	const size_t colon = entry.playerId.find(':');
	if (colon == std::string::npos || colon == 0 || colon + 1 == entry.playerId.size() ||
			!utf8::isPrintable(entry.playerId, kMaxTextBytes)) {
		throw std::invalid_argument("a player id has the form provider:id");
	}
	if (!entry.name.empty() && !utf8::isPrintable(entry.name, kMaxTextBytes)) {
		throw std::invalid_argument("the name must be printable");
	}
}

}  // namespace

Whitelist::Whitelist(std::string path) : m_path(std::move(path)) {
	privateList::load(m_path, [this](const JsonValue& value) {
		WhitelistEntry entry{privateList::textField(value, "playerId"),
				privateList::textField(value, "name")};
		requireValid(entry);
		m_entries.push_back(std::move(entry));
	});
}

void Whitelist::save() const {
	JsonValue document = JsonValue::array();
	for (const WhitelistEntry& entry : m_entries) {
		JsonValue value = JsonValue::object();
		value.set("playerId", entry.playerId);
		value.set("name", entry.name);
		document.pushBack(std::move(value));
	}
	privateList::save(m_path, document);
}

bool Whitelist::contains(const std::string& playerId) const {
	return !playerId.empty() &&
		   std::any_of(m_entries.begin(), m_entries.end(),
				   [&](const WhitelistEntry& entry) { return entry.playerId == playerId; });
}

void Whitelist::add(const WhitelistEntry& entry) {
	requireValid(entry);
	const auto listed = std::find_if(m_entries.begin(), m_entries.end(),
			[&](const WhitelistEntry& other) { return other.playerId == entry.playerId; });
	if (listed == m_entries.end()) {
		m_entries.push_back(entry);
	} else {
		listed->name = entry.name;
	}
	save();
}

bool Whitelist::remove(const std::string& playerId) {
	const auto kept = std::remove_if(m_entries.begin(), m_entries.end(),
			[&](const WhitelistEntry& entry) { return entry.playerId == playerId; });
	if (kept == m_entries.end()) return false;
	m_entries.erase(kept, m_entries.end());
	save();
	return true;
}

}  // namespace bird
