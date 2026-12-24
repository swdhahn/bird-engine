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

ServerSettings ServerSettings::fromJson(const std::string& text) {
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
	if (const JsonValue* dedicated = field(*parsed, "dedicated")) {
		if (!dedicated->isBool()) {
			throw std::invalid_argument("ServerSettings: dedicated must be a boolean");
		}
		settings.dedicated = dedicated->asBool();
	}

	const double port = requireNumber(*parsed, "port", settings.port);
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
	return object.dump(2);
}

ServerSettings ServerSettings::loadFile(const std::string& path) {
	std::ifstream input(path);
	if (!input) throw std::runtime_error("ServerSettings: cannot read " + path);
	std::ostringstream buffer;
	buffer << input.rdbuf();
	ServerSettings settings = fromJson(buffer.str());
	if (settings.identityFile.empty()) {
		settings.identityFile = std::filesystem::path(path).replace_extension(".key").string();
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
