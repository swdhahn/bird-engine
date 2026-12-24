#ifndef BIRD_NETWORK_WIRE_NETVALUE_H
#define BIRD_NETWORK_WIRE_NETVALUE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../replication/NetField.h"
#include "BitBuffer.h"

namespace bird {

/** A value whose type is known only at run time, as scripts need. */
struct NetValue {
	/** Bool (0 or 1) or Int. */
	int64_t integer = 0;
	/** Float: x. Vector3: x, y, z. Rotation: x, y, z, w. */
	double parts[4] = {};
	std::string text;
};

/**
 * Describes a NetValue and converts it to and from the wire. Decoding rejects
 * everything that encoding cannot produce, so scripts never see hostile data.
 */
class NetValueType {
   public:
	enum class Kind : uint8_t { Bool, Int, Float, Vector3, Rotation, Text };

	/** Longest text, in bytes of UTF-8. */
	static constexpr size_t kMaxTextBytes = 1000;

	static NetValueType boolean();
	/** @throws std::invalid_argument for an empty range, or one wider than 32 bits. */
	static NetValueType integer(int64_t minimum, int64_t maximum);
	/** @throws std::invalid_argument when `quant` is invalid. Omitted, floats travel exactly. */
	static NetValueType number(const std::optional<NetQuant>& quant = std::nullopt);
	/** @throws std::invalid_argument when `quant` is invalid. Omitted, floats travel exactly. */
	static NetValueType vector3(const std::optional<NetQuant>& quant = std::nullopt);
	static NetValueType rotation();
	/** @throws std::invalid_argument when `maxBytes` is outside 1..kMaxTextBytes. */
	static NetValueType text(size_t maxBytes);

	Kind kind() const {
		return m_kind;
	}
	/** Significant bits of each word. Empty for text, whose size varies. */
	const std::vector<uint8_t>& wordBits() const {
		return m_wordBits;
	}
	/** Largest encoded size. */
	size_t maxBits() const;

	/**
	 * Converts any value but text to wordBits().size() words.
	 * @throws std::invalid_argument for an integer outside its range or a non-finite float.
	 */
	void encode(const NetValue& value, uint32_t* words) const;
	/** @return False when encode() cannot have produced the words. */
	bool decode(const uint32_t* words, NetValue& out) const;

	/** @throws std::invalid_argument when the value does not fit its type. */
	void write(BitWriter& writer, const NetValue& value) const;
	/** @return False when write() cannot have produced the data. */
	bool read(BitReader& reader, NetValue& out) const;

   private:
	static constexpr size_t kMaxWords = 3;

	NetValueType(Kind kind, std::vector<uint8_t> wordBits)
		: m_kind(kind), m_wordBits(std::move(wordBits)) {}
	static NetValueType floats(Kind kind, size_t count, const std::optional<NetQuant>& quant);
	void writeText(BitWriter& writer, const std::string& text) const;
	bool readText(BitReader& reader, std::string& out) const;

	Kind m_kind;
	std::vector<uint8_t> m_wordBits;
	int64_t m_minimum = 0;
	/** Int: maximum minus minimum. Text: most bytes. */
	uint32_t m_span = 0;
	/** Bits that hold m_span. */
	unsigned m_spanBits = 0;
	std::optional<QuantizedRange> m_range;
};

using NetSchema = std::vector<NetValueType>;
using NetValues = std::vector<NetValue>;

/** Largest encoded size of a whole schema, in bits. */
size_t maxBits(const NetSchema& schema);

/** @throws std::invalid_argument when the values do not fit the schema. */
void writeValues(BitWriter& writer, const NetSchema& schema, const NetValues& values);
/** @return False when writeValues() cannot have produced the data. */
bool readValues(BitReader& reader, const NetSchema& schema, NetValues& out);

}  // namespace bird

#endif	// BIRD_NETWORK_WIRE_NETVALUE_H
