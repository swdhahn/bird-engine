#include "NetValue.h"

#include <numeric>
#include <stdexcept>
#include <utility>

#include "../../util/Utf8.h"

namespace bird {
namespace {

unsigned bitsFor(uint32_t largest) {
	unsigned bits = 1;
	while (bits < 32 && (largest >> bits) != 0) bits++;
	return bits;
}

/** Text that survives the trip through a C string into a script. */
bool isCleanText(const std::string& text) {
	return text.find('\0') == std::string::npos && utf8::isValid(text);
}

}  // namespace

NetValueType NetValueType::boolean() {
	return NetValueType(Kind::Bool, {1});
}

NetValueType NetValueType::integer(int64_t minimum, int64_t maximum) {
	const uint64_t span = static_cast<uint64_t>(maximum) - static_cast<uint64_t>(minimum);
	if (maximum <= minimum || span > UINT32_MAX) {
		throw std::invalid_argument("NetValueType: invalid integer range");
	}
	const unsigned bits = bitsFor(static_cast<uint32_t>(span));
	NetValueType type(Kind::Int, {static_cast<uint8_t>(bits)});
	type.m_minimum = minimum;
	type.m_span = static_cast<uint32_t>(span);
	type.m_spanBits = bits;
	return type;
}

NetValueType NetValueType::floats(Kind kind, size_t count, const std::optional<NetQuant>& quant) {
	std::optional<QuantizedRange> range;
	if (quant) range.emplace(quant->minimum, quant->maximum, quant->precision);
	NetValueType type(kind,
			std::vector<uint8_t>(count, static_cast<uint8_t>(range ? range->bitCount() : 32)));
	type.m_range = range;
	return type;
}

NetValueType NetValueType::number(const std::optional<NetQuant>& quant) {
	return floats(Kind::Float, 1, quant);
}

NetValueType NetValueType::vector3(const std::optional<NetQuant>& quant) {
	return floats(Kind::Vector3, 3, quant);
}

NetValueType NetValueType::rotation() {
	return NetValueType(Kind::Rotation, {32});
}

NetValueType NetValueType::text(size_t maxBytes) {
	if (maxBytes == 0 || maxBytes > kMaxTextBytes) {
		throw std::invalid_argument("NetValueType: text holds 1 to 1000 bytes");
	}
	NetValueType type(Kind::Text, {});
	type.m_span = static_cast<uint32_t>(maxBytes);
	type.m_spanBits = bitsFor(type.m_span);
	return type;
}

size_t NetValueType::maxBits() const {
	if (m_kind == Kind::Text) return m_spanBits + size_t{8} * m_span;
	return std::accumulate(m_wordBits.begin(), m_wordBits.end(), size_t{0});
}

void NetValueType::encode(const NetValue& value, uint32_t* words) const {
	switch (m_kind) {
		case Kind::Bool:
			words[0] = value.integer != 0 ? 1u : 0u;
			return;
		case Kind::Int: {
			const uint64_t offset =
					static_cast<uint64_t>(value.integer) - static_cast<uint64_t>(m_minimum);
			if (value.integer < m_minimum || offset > m_span) {
				throw std::invalid_argument("NetValueType: " + std::to_string(value.integer) +
											" is outside the declared range");
			}
			words[0] = static_cast<uint32_t>(offset);
			return;
		}
		case Kind::Float:
		case Kind::Vector3:
			for (size_t index = 0; index < m_wordBits.size(); index++) {
				const float part = static_cast<float>(value.parts[index]);
				if (m_range) {
					words[index] = m_range->encode(part);
				} else if (!net::packFloat(part, words[index])) {
					throw std::invalid_argument("NetValueType: non-finite value");
				}
			}
			return;
		case Kind::Rotation:
			words[0] = net::packRotation(Quaternion(static_cast<float>(value.parts[3]),
					static_cast<float>(value.parts[0]), static_cast<float>(value.parts[1]),
					static_cast<float>(value.parts[2])));
			return;
		case Kind::Text:
			break;
	}
	throw std::invalid_argument("NetValueType: text has no fixed size");
}

bool NetValueType::decode(const uint32_t* words, NetValue& out) const {
	switch (m_kind) {
		case Kind::Bool:
			out.integer = words[0] != 0 ? 1 : 0;
			return words[0] <= 1;
		case Kind::Int:
			if (words[0] > m_span) return false;
			out.integer = m_minimum + static_cast<int64_t>(words[0]);
			return true;
		case Kind::Float:
		case Kind::Vector3:
			for (size_t index = 0; index < m_wordBits.size(); index++) {
				float part = 0.0f;
				if (m_range) {
					if (words[index] > m_range->maximumRaw()) return false;
					part = m_range->decode(words[index]);
				} else if (!net::unpackFloat(words[index], part)) {
					return false;
				}
				out.parts[index] = part;
			}
			return true;
		case Kind::Rotation: {
			Quaternion rotation;
			if (!net::unpackRotation(words[0], rotation)) return false;
			out.parts[0] = rotation.x;
			out.parts[1] = rotation.y;
			out.parts[2] = rotation.z;
			out.parts[3] = rotation.w;
			return true;
		}
		case Kind::Text:
			break;
	}
	return false;
}

void NetValueType::write(BitWriter& writer, const NetValue& value) const {
	if (m_kind == Kind::Text) {
		writeText(writer, value.text);
		return;
	}
	uint32_t words[kMaxWords] = {};
	encode(value, words);
	for (size_t index = 0; index < m_wordBits.size(); index++) {
		writer.bits(words[index], m_wordBits[index]);
	}
}

bool NetValueType::read(BitReader& reader, NetValue& out) const {
	if (m_kind == Kind::Text) return readText(reader, out.text);
	uint32_t words[kMaxWords] = {};
	for (size_t index = 0; index < m_wordBits.size(); index++) {
		if (!reader.bits(words[index], m_wordBits[index])) return false;
	}
	return decode(words, out);
}

void NetValueType::writeText(BitWriter& writer, const std::string& text) const {
	if (text.size() > m_span || !isCleanText(text)) {
		throw std::invalid_argument("NetValueType: text is too long or malformed");
	}
	writer.bits(static_cast<uint32_t>(text.size()), m_spanBits);
	for (const char character : text) writer.bits(static_cast<unsigned char>(character), 8);
}

bool NetValueType::readText(BitReader& reader, std::string& out) const {
	uint32_t size = 0;
	if (!reader.bits(size, m_spanBits) || size > m_span) return false;
	std::string text;
	text.reserve(size);
	for (uint32_t index = 0; index < size; index++) {
		uint32_t character = 0;
		if (!reader.bits(character, 8)) return false;
		text.push_back(static_cast<char>(character));
	}
	if (!isCleanText(text)) return false;
	out = std::move(text);
	return true;
}

size_t maxBits(const NetSchema& schema) {
	size_t total = 0;
	for (const NetValueType& type : schema) total += type.maxBits();
	return total;
}

void writeValues(BitWriter& writer, const NetSchema& schema, const NetValues& values) {
	if (values.size() != schema.size()) {
		throw std::invalid_argument("writeValues: expected " + std::to_string(schema.size()) +
									" values, got " + std::to_string(values.size()));
	}
	for (size_t index = 0; index < schema.size(); index++) {
		schema[index].write(writer, values[index]);
	}
}

bool readValues(BitReader& reader, const NetSchema& schema, NetValues& out) {
	NetValues values(schema.size());
	for (size_t index = 0; index < schema.size(); index++) {
		if (!schema[index].read(reader, values[index])) return false;
	}
	out = std::move(values);
	return true;
}

}  // namespace bird
