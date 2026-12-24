#ifndef BIRD_NETWORK_WIRE_QUANTIZE_H
#define BIRD_NETWORK_WIRE_QUANTIZE_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

#include "../../util/Math.h"
#include "BitBuffer.h"

namespace bird {

/**
 * Maps a bounded float onto the fewest whole bits that honour a precision.
 *
 * Values outside the range are clamped. The decoded value differs from the
 * clamped input by at most half the precision, plus float rounding.
 */
class QuantizedRange {
   public:
	/** @throws std::invalid_argument for a non-finite or empty range, or one above 32 bits. */
	QuantizedRange(float minimum, float maximum, float precision)
		: m_minimum(minimum), m_span(static_cast<double>(maximum) - minimum) {
		// A decimal precision such as 0.01f is slightly off as a float. Without
		// the tolerance, -1 to 1 would get 201 steps and no exact zero.
		const double steps = std::ceil(m_span / precision * (1.0 - 1.0e-6));
		if (!std::isfinite(minimum) || !std::isfinite(maximum) || !(precision > 0.0f) ||
				!(m_span > 0.0) || !(steps <= 4294967295.0)) {
			throw std::invalid_argument("QuantizedRange: invalid range or precision");
		}
		m_steps = static_cast<uint32_t>(steps);
		while (m_bits < 32 && (m_steps >> m_bits) != 0) m_bits++;
	}

	/** Largest raw value encode() produces. */
	uint32_t maximumRaw() const {
		return m_steps;
	}
	unsigned bitCount() const {
		return m_bits;
	}

	/** @throws std::invalid_argument when `value` is non-finite. */
	uint32_t encode(float value) const {
		if (!std::isfinite(value)) {
			throw std::invalid_argument("QuantizedRange: non-finite value");
		}
		const double unit = std::clamp((static_cast<double>(value) - m_minimum) / m_span, 0.0, 1.0);
		return static_cast<uint32_t>(std::floor(unit * m_steps + 0.5));
	}

	float decode(uint32_t raw) const {
		return static_cast<float>(m_minimum + m_span * (static_cast<double>(raw) / m_steps));
	}

	void write(BitWriter& writer, float value) const {
		writer.bits(encode(value), m_bits);
	}

	/** Fails the reader on a raw value that no encoder can produce. */
	bool read(BitReader& reader, float& out) const {
		uint32_t raw = 0;
		if (!reader.bits(raw, m_bits)) return false;
		if (raw > m_steps) {
			reader.fail();
			return false;
		}
		out = decode(raw);
		return true;
	}

   private:
	double m_minimum;
	double m_span;
	uint32_t m_steps = 0;
	unsigned m_bits = 0;
};

/** Bits per retained quaternion component; a rotation costs 3 * 10 + 2 = 32 bits. */
constexpr unsigned kRotationComponentBits = 10;

/**
 * Writes a rotation as its three smallest components. A zero quaternion is
 * written as identity.
 * @throws std::invalid_argument when a component is non-finite.
 */
inline void writeRotation(BitWriter& writer, const Quaternion& rotation) {
	float parts[4] = {rotation.x, rotation.y, rotation.z, rotation.w};
	double lengthSquared = 0.0;
	for (float part : parts) {
		if (!std::isfinite(part)) throw std::invalid_argument("writeRotation: non-finite rotation");
		lengthSquared += static_cast<double>(part) * part;
	}
	if (lengthSquared < 1.0e-12) {
		parts[0] = parts[1] = parts[2] = 0.0f;
		parts[3] = 1.0f;
		lengthSquared = 1.0;
	}
	unsigned largest = 0;
	for (unsigned index = 1; index < 4; index++) {
		if (std::fabs(parts[index]) > std::fabs(parts[largest])) largest = index;
	}
	// The largest component is rebuilt as positive, so the others carry its sign.
	const double scale = (parts[largest] < 0.0f ? -1.0 : 1.0) / std::sqrt(lengthSquared);
	constexpr double kHalfRange = (1 << (kRotationComponentBits - 1)) - 1;
	constexpr double kSqrt2 = 1.41421356237309504880;
	writer.bits(largest, 2);
	for (unsigned index = 0; index < 4; index++) {
		if (index == largest) continue;
		const double unit = std::clamp(parts[index] * scale * kSqrt2, -1.0, 1.0);
		writer.bits(static_cast<uint32_t>(std::floor(unit * kHalfRange + 0.5) + kHalfRange),
				kRotationComponentBits);
	}
}

/** Reads a unit rotation. Fails the reader on components no encoder can produce. */
inline bool readRotation(BitReader& reader, Quaternion& out) {
	constexpr double kHalfRange = (1 << (kRotationComponentBits - 1)) - 1;
	constexpr double kSqrt2 = 1.41421356237309504880;
	uint32_t largest = 0;
	if (!reader.bits(largest, 2)) return false;
	double parts[4] = {};
	double sumSquares = 0.0;
	for (unsigned index = 0; index < 4; index++) {
		if (index == largest) continue;
		uint32_t raw = 0;
		if (!reader.bits(raw, kRotationComponentBits)) return false;
		parts[index] = (raw - kHalfRange) / kHalfRange / kSqrt2;
		sumSquares += parts[index] * parts[index];
	}
	// Three retained components of a unit quaternion never exceed 3/4 in square
	// sum; the margin admits rounding.
	if (sumSquares > 0.76) {
		reader.fail();
		return false;
	}
	parts[largest] = std::sqrt(1.0 - sumSquares);
	out = Quaternion(static_cast<float>(parts[3]), static_cast<float>(parts[0]),
			static_cast<float>(parts[1]), static_cast<float>(parts[2]));
	return true;
}

}  // namespace bird

#endif	// BIRD_NETWORK_WIRE_QUANTIZE_H
