#ifndef BIRD_NETWORK_WIRE_BITBUFFER_H
#define BIRD_NETWORK_WIRE_BITBUFFER_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace bird {

/**
 * Packs values of 1 to 32 bits into a caller-owned buffer, least significant
 * bit first, independent of host endianness.
 *
 * A write that does not fit sets overflowed() and changes nothing. Take a
 * mark() before an optional record and restore() that mark to discard the
 * record, which lets a snapshot fill a datagram exactly.
 */
class BitWriter {
   public:
	struct Mark {
		size_t bit = 0;
		uint8_t partial = 0;
	};

	BitWriter(uint8_t* buffer, size_t capacity) : m_buffer(buffer), m_capacityBits(capacity * 8) {
		if (buffer == nullptr && capacity > 0) {
			throw std::invalid_argument("BitWriter: null buffer");
		}
	}

	/** @throws std::invalid_argument when `count` is outside 1..32 or `value` needs more bits. */
	void bits(uint32_t value, unsigned count) {
		if (count == 0 || count > 32 || (count < 32 && (value >> count) != 0)) {
			throw std::invalid_argument("BitWriter: value does not fit the bit count");
		}
		if (m_overflowed || count > m_capacityBits - m_bit) {
			m_overflowed = true;
			return;
		}
		while (count > 0) {
			const unsigned offset = static_cast<unsigned>(m_bit & 7u);
			const unsigned taken = count < 8 - offset ? count : 8 - offset;
			const uint8_t part = static_cast<uint8_t>((value & ((1u << taken) - 1u)) << offset);
			uint8_t& target = m_buffer[m_bit >> 3];
			// Starting a byte overwrites stale contents, so the tail is always zero-padded.
			target = offset == 0 ? part : static_cast<uint8_t>(target | part);
			value >>= taken;
			count -= taken;
			m_bit += taken;
		}
	}

	void boolean(bool value) {
		bits(value ? 1u : 0u, 1);
	}

	void f32(float value) {
		uint32_t raw = 0;
		static_assert(sizeof(raw) == sizeof(value), "float must be 32-bit");
		std::memcpy(&raw, &value, sizeof(raw));
		bits(raw, 32);
	}

	/** Writes a 2-bit size class and 4, 8, 16, or 32 bits. Small values cost 6 bits. */
	void varU32(uint32_t value) {
		const unsigned sizeClass = value < 16u ? 0 : value < 256u ? 1 : value < 65536u ? 2 : 3;
		bits(sizeClass, 2);
		bits(value, 4u << sizeClass);
	}

	/**
	 * Copies whole bytes. Requires a byte-aligned position.
	 * @throws std::logic_error when the position is not byte-aligned.
	 */
	void bytes(const uint8_t* data, size_t size) {
		if ((m_bit & 7u) != 0) throw std::logic_error("BitWriter: unaligned byte copy");
		if (m_overflowed || size > (m_capacityBits - m_bit) / 8) {
			m_overflowed = true;
			return;
		}
		if (size > 0) std::memcpy(m_buffer + (m_bit >> 3), data, size);
		m_bit += size * 8;
	}

	Mark mark() const {
		return {m_bit, (m_bit & 7u) != 0 ? m_buffer[m_bit >> 3] : static_cast<uint8_t>(0)};
	}

	/** Discards everything written since `mark` and clears overflowed(). */
	void restore(const Mark& mark) {
		m_bit = mark.bit;
		if ((m_bit & 7u) != 0) m_buffer[m_bit >> 3] = mark.partial;
		m_overflowed = false;
	}

	bool overflowed() const {
		return m_overflowed;
	}
	size_t bitCount() const {
		return m_bit;
	}
	size_t byteCount() const {
		return (m_bit + 7) >> 3;
	}
	size_t remainingBits() const {
		return m_capacityBits - m_bit;
	}

   private:
	uint8_t* m_buffer;
	size_t m_capacityBits;
	size_t m_bit = 0;
	bool m_overflowed = false;
};

/**
 * Reads what BitWriter wrote. A read past the end marks the reader failed;
 * every later read then fails without touching its output.
 */
class BitReader {
   public:
	BitReader(const uint8_t* data, size_t size)
		: m_data(data), m_sizeBits(data == nullptr ? 0 : size * 8) {}

	/** @throws std::invalid_argument when `count` is outside 1..32. */
	bool bits(uint32_t& out, unsigned count) {
		if (count == 0 || count > 32) {
			throw std::invalid_argument("BitReader: bit count outside 1..32");
		}
		if (!m_ok || count > m_sizeBits - m_bit) {
			m_ok = false;
			return false;
		}
		uint32_t value = 0;
		unsigned filled = 0;
		while (filled < count) {
			const unsigned offset = static_cast<unsigned>(m_bit & 7u);
			const unsigned wanted = count - filled;
			const unsigned taken = wanted < 8 - offset ? wanted : 8 - offset;
			const uint32_t part =
					(static_cast<uint32_t>(m_data[m_bit >> 3]) >> offset) & ((1u << taken) - 1u);
			value |= part << filled;
			filled += taken;
			m_bit += taken;
		}
		out = value;
		return true;
	}

	bool boolean(bool& out) {
		uint32_t raw = 0;
		if (!bits(raw, 1)) return false;
		out = raw != 0;
		return true;
	}

	bool f32(float& out) {
		uint32_t raw = 0;
		if (!bits(raw, 32)) return false;
		std::memcpy(&out, &raw, sizeof(out));
		return true;
	}

	bool varU32(uint32_t& out) {
		uint32_t sizeClass = 0;
		return bits(sizeClass, 2) && bits(out, 4u << sizeClass);
	}

	/**
	 * Returns a view of whole bytes inside the source buffer. Requires a
	 * byte-aligned position.
	 * @throws std::logic_error when the position is not byte-aligned.
	 */
	bool view(const uint8_t*& out, size_t size) {
		if (!m_ok || size > (m_sizeBits - m_bit) / 8) {
			m_ok = false;
			return false;
		}
		if ((m_bit & 7u) != 0) throw std::logic_error("BitReader: unaligned byte view");
		out = m_data + (m_bit >> 3);
		m_bit += size * 8;
		return true;
	}

	/** Marks the input invalid, for semantic checks made by a decoder. */
	void fail() {
		m_ok = false;
	}

	bool ok() const {
		return m_ok;
	}
	size_t remainingBits() const {
		return m_ok ? m_sizeBits - m_bit : 0;
	}

	/** True when only zero padding, shorter than one byte, remains. */
	bool exhausted() const {
		if (!m_ok || m_sizeBits - m_bit >= 8) return false;
		return m_bit == m_sizeBits || (m_data[m_bit >> 3] >> (m_bit & 7u)) == 0;
	}

   private:
	const uint8_t* m_data;
	size_t m_sizeBits;
	size_t m_bit = 0;
	bool m_ok = true;
};

}  // namespace bird

#endif	// BIRD_NETWORK_WIRE_BITBUFFER_H
