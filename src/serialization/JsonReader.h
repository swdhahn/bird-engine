#ifndef BIRD_SERIALIZATION_JSONREADER_H
#define BIRD_SERIALIZATION_JSONREADER_H

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

#include "Json.h"

namespace bird {

/**
 * Reads validated values from a JSON object. Every member function throws
 * std::runtime_error, naming the source and the key, when a value is missing,
 * has the wrong type, or lies out of range. The object must outlive the reader.
 */
class JsonReader {
   public:
	/** @param source What is read, for error messages. */
	JsonReader(const JsonValue& object, std::string source)
		: m_object(object), m_source(std::move(source)) {
		if (!object.isObject()) fail("is not an object");
	}

	[[noreturn]] void fail(const std::string& what) const {
		throw std::runtime_error(m_source + " " + what);
	}

	bool has(const char* key) const {
		return m_object.find(key) != nullptr;
	}

	const JsonValue& at(const char* key) const {
		const JsonValue* value = m_object.find(key);
		if (value == nullptr) fail(std::string("is missing ") + key);
		return *value;
	}

	double number(const char* key, double low, double high) const {
		const JsonValue& value = at(key);
		const double result = value.asDouble();
		if (!value.isNumber() || !(result >= low && result <= high)) {
			fail(std::string("has an invalid ") + key);
		}
		return result;
	}

	float real(const char* key, double low = -1.0e9, double high = 1.0e9) const {
		return static_cast<float>(number(key, low, high));
	}

	template <typename Integer>
	Integer integer(const char* key, int64_t low, int64_t high) const {
		number(key, static_cast<double>(low), static_cast<double>(high));
		if (!at(key).isInt()) fail(std::string("needs a whole number for ") + key);
		return static_cast<Integer>(at(key).asInt());
	}

	bool boolean(const char* key) const {
		if (!at(key).isBool()) fail(std::string("needs true or false for ") + key);
		return at(key).asBool();
	}

	const std::string& text(const char* key) const {
		if (!at(key).isString()) fail(std::string("needs a text for ") + key);
		return at(key).asString();
	}

	const JsonValue::Array& array(const char* key) const {
		if (!at(key).isArray()) fail(std::string("needs a list for ") + key);
		return at(key).asArray();
	}

	JsonReader object(const char* key) const {
		return JsonReader(at(key), m_source + " " + key);
	}

   private:
	const JsonValue& m_object;
	std::string m_source;
};

}  // namespace bird

#endif	// BIRD_SERIALIZATION_JSONREADER_H
