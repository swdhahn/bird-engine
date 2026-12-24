#include "ServerSettings.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include "../../serialization/Json.h"
#include "../crypto/NetCrypto.h"

namespace bird {
namespace {

const JsonValue* field(const JsonValue& object, const char* key) {
	if (!object.isObject()) {
		throw std::invalid_argument("ServerSettings: document must be a JSON object");
	}
	return object.find(key);
}

std::string requireString(const JsonValue& object, const char* key, const std::string& fallback) {
	const JsonValue* value = field(object, key);
	if (value == nullptr) return fallback;
	if (!value->isString()) {
		throw std::invalid_argument(std::string("ServerSettings: ") + key + " must be a string");
	}
	return value->asString();
}

bool requireBool(const JsonValue& object, const char* key, bool fallback) {
	const JsonValue* value = field(object, key);
	if (value == nullptr) return fallback;
	if (!value->isBool()) {
		throw std::invalid_argument(std::string("ServerSettings: ") + key + " must be a boolean");
	}
	return value->asBool();
}

std::vector<std::string> requireStrings(const JsonValue& list, const char* key) {
	const std::invalid_argument invalid(
			std::string("ServerSettings: ") + key + " must be a list of strings");
	if (!list.isArray()) throw invalid;
	std::vector<std::string> texts;
	for (const JsonValue& entry : list.asArray()) {
		if (!entry.isString()) throw invalid;
		texts.push_back(entry.asString());
	}
	return texts;
}

double requireNumber(const JsonValue& object, const char* key, double fallback) {
	const JsonValue* value = field(object, key);
	if (value == nullptr) return fallback;
	if (!value->isNumber()) {
		throw std::invalid_argument(std::string("ServerSettings: ") + key + " must be a number");
	}
	return value->asDouble();
}

}  // namespace

void ServerSettings::setPassword(const std::string& password) {
	passwordHash = password.empty() ? std::string() : hashPassword(password);
}

ServerSettings ServerSettings::fromJson(const std::string& text, uint16_t defaultPort) {
	std::string error;
	const std::optional<JsonValue> parsed = JsonValue::parse(text, &error);
	if (!parsed.has_value()) {
		throw std::invalid_argument("ServerSettings: " + error);
	}
	ServerSettings settings;
	settings.name = requireString(*parsed, "name", settings.name);
	settings.bindAddress = requireString(*parsed, "bindAddress", settings.bindAddress);
	settings.scene = requireString(*parsed, "scene", settings.scene);
	settings.passwordHash = requireString(*parsed, "passwordHash", settings.passwordHash);
	settings.identityFile = requireString(*parsed, "identityFile", settings.identityFile);
	settings.gameId = requireString(*parsed, "gameId", settings.gameId);
	const std::string password = requireString(*parsed, "password", "");
	if (!password.empty()) settings.setPassword(password);
	settings.dedicated = requireBool(*parsed, "dedicated", settings.dedicated);
	settings.allowGuests = requireBool(*parsed, "allowGuests", settings.allowGuests);
	settings.banFile = requireString(*parsed, "banFile", settings.banFile);
	settings.whitelist = requireBool(*parsed, "whitelist", settings.whitelist);
	settings.whitelistFile = requireString(*parsed, "whitelistFile", settings.whitelistFile);
	settings.publicListing = requireBool(*parsed, "publicListing", settings.publicListing);
	settings.directory = requireString(*parsed, "directory", settings.directory);
	if (const JsonValue* providers = field(*parsed, "identityProviders")) {
		settings.identityProviders = requireStrings(*providers, "identityProviders");
	}

	const double port = requireNumber(*parsed, "port", defaultPort);
	if (port < 1.0 || port > 65535.0 || port != static_cast<double>(static_cast<uint16_t>(port))) {
		throw std::invalid_argument("ServerSettings: port must be an integer from 1 to 65535");
	}
	settings.port = static_cast<uint16_t>(port);

	const double maxPlayers = requireNumber(*parsed, "maxPlayers", settings.maxPlayers);
	if (maxPlayers < 1.0 || maxPlayers > 65535.0 ||
			maxPlayers != static_cast<double>(static_cast<uint16_t>(maxPlayers))) {
		throw std::invalid_argument(
				"ServerSettings: maxPlayers must be an integer from 1 to 65535");
	}
	settings.maxPlayers = static_cast<uint16_t>(maxPlayers);

	settings.tickRate = static_cast<float>(requireNumber(*parsed, "tickRate", settings.tickRate));
	if (!(settings.tickRate > 0.0f) || settings.tickRate > 240.0f) {
		throw std::invalid_argument("ServerSettings: tickRate must be in (0, 240]");
	}
	settings.timeoutSeconds =
			static_cast<float>(requireNumber(*parsed, "timeoutSeconds", settings.timeoutSeconds));
	if (!(settings.timeoutSeconds > 0.0f)) {
		throw std::invalid_argument("ServerSettings: timeoutSeconds must be positive");
	}
	settings.interpolationDelay = static_cast<float>(
			requireNumber(*parsed, "interpolationDelay", settings.interpolationDelay));
	if (!(settings.interpolationDelay >= 0.0f)) {
		throw std::invalid_argument("ServerSettings: interpolationDelay must be >= 0");
	}
	settings.viewDistance =
			static_cast<float>(requireNumber(*parsed, "viewDistance", settings.viewDistance));
	if (!(settings.viewDistance >= 0.0f) || !std::isfinite(settings.viewDistance)) {
		throw std::invalid_argument("ServerSettings: viewDistance must be >= 0");
	}
	settings.maxRewind =
			static_cast<float>(requireNumber(*parsed, "maxRewind", settings.maxRewind));
	if (!(settings.maxRewind >= 0.0f) || settings.maxRewind > 1.0f) {
		throw std::invalid_argument("ServerSettings: maxRewind must be in [0, 1]");
	}
	settings.loadSeconds =
			static_cast<float>(requireNumber(*parsed, "loadSeconds", settings.loadSeconds));
	if (!(settings.loadSeconds > 0.0f) || !std::isfinite(settings.loadSeconds)) {
		throw std::invalid_argument("ServerSettings: loadSeconds must be positive");
	}
	settings.reconnectSeconds = static_cast<float>(
			requireNumber(*parsed, "reconnectSeconds", settings.reconnectSeconds));
	if (!(settings.reconnectSeconds >= 0.0f) || !std::isfinite(settings.reconnectSeconds)) {
		throw std::invalid_argument("ServerSettings: reconnectSeconds must be >= 0");
	}
	return settings;
}

std::string ServerSettings::toJson() const {
	JsonValue object = JsonValue::object();
	object.set("name", name);
	object.set("bindAddress", bindAddress);
	object.set("port", static_cast<int32_t>(port));
	object.set("maxPlayers", static_cast<int32_t>(maxPlayers));
	object.set("tickRate", static_cast<double>(tickRate));
	object.set("scene", scene);
	object.set("passwordHash", passwordHash);
	object.set("identityFile", identityFile);
	object.set("gameId", gameId);
	object.set("dedicated", dedicated);
	object.set("timeoutSeconds", static_cast<double>(timeoutSeconds));
	object.set("interpolationDelay", static_cast<double>(interpolationDelay));
	object.set("viewDistance", static_cast<double>(viewDistance));
	object.set("maxRewind", static_cast<double>(maxRewind));
	object.set("loadSeconds", static_cast<double>(loadSeconds));
	JsonValue providers = JsonValue::array();
	for (const std::string& provider : identityProviders) providers.pushBack(provider);
	object.set("identityProviders", std::move(providers));
	object.set("allowGuests", allowGuests);
	object.set("banFile", banFile);
	object.set("whitelist", whitelist);
	object.set("whitelistFile", whitelistFile);
	object.set("reconnectSeconds", static_cast<double>(reconnectSeconds));
	object.set("publicListing", publicListing);
	object.set("directory", directory);
	return object.dump(2);
}

ServerSettings ServerSettings::loadFile(const std::string& path, uint16_t defaultPort) {
	std::ifstream input(path);
	if (!input) throw std::runtime_error("ServerSettings: cannot read " + path);
	std::ostringstream buffer;
	buffer << input.rdbuf();
	ServerSettings settings = fromJson(buffer.str(), defaultPort);
	if (settings.identityFile.empty()) {
		settings.identityFile = std::filesystem::path(path).replace_extension(".key").string();
	}
	if (settings.banFile.empty()) {
		settings.banFile = std::filesystem::path(path).replace_extension(".bans.json").string();
	}
	if (settings.whitelistFile.empty()) {
		settings.whitelistFile =
				std::filesystem::path(path).replace_extension(".whitelist.json").string();
	}
	return settings;
}

void ServerSettings::saveFile(const std::string& path) const {
	std::ofstream output(path, std::ios::binary | std::ios::trunc);
	if (!output) throw std::runtime_error("ServerSettings: cannot write " + path);
	output << toJson();
	if (!output) throw std::runtime_error("ServerSettings: failed while writing " + path);
}

}  // namespace bird
