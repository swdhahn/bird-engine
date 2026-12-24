#include "PrivateList.h"

#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>

#include "../NetErrors.h"
#include "../crypto/PrivateFile.h"

namespace bird::privateList {

void load(const std::string& path, const std::function<void(const JsonValue&)>& accept) {
	if (path.empty() || !std::filesystem::exists(path)) return;
	std::ifstream input(path, std::ios::binary);
	std::ostringstream text;
	text << input.rdbuf();
	if (!input) throw NetError("cannot read " + path);
	std::string error;
	const std::optional<JsonValue> document = JsonValue::parse(text.str(), &error);
	try {
		if (!document) throw std::invalid_argument(error);
		if (!document->isArray()) throw std::invalid_argument("expected a list");
		for (const JsonValue& entry : document->asArray()) accept(entry);
	} catch (const std::invalid_argument& problem) {
		throw NetError("malformed file " + path + ": " + problem.what());
	}
}

void save(const std::string& path, const JsonValue& entries) {
	if (path.empty()) return;
	const std::string text = entries.dump(2);
	const std::string temporary = path + ".tmp";
	std::error_code error;
	std::filesystem::remove(temporary, error);	// left behind by a crash
	std::optional<PrivateFile> file =
			PrivateFile::create(temporary, PrivateAccess::OwnerAndAdministrators);
	if (!file) throw NetError("cannot write " + temporary);
	try {
		file->write(text.data(), text.size());
	} catch (...) {
		file->discard();
		throw;
	}
	file.reset();
	std::filesystem::rename(temporary, path, error);
	if (error) throw NetError("cannot replace " + path);
}

std::string textField(const JsonValue& entry, const char* key) {
	if (!entry.isObject()) throw std::invalid_argument("every entry must be an object");
	const JsonValue* value = entry.find(key);
	if (value == nullptr) return "";
	if (!value->isString()) throw std::invalid_argument(std::string(key) + " must be a string");
	return value->asString();
}

}  // namespace bird::privateList
