#ifndef BIRD_NETWORK_WIRE_NETBUFFER_H
#define BIRD_NETWORK_WIRE_NETBUFFER_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bird {

/**
 * Little-endian byte sink for wire codecs.
 *
 * Multi-byte integers are written least-significant byte first so the layout
 * does not depend on the host endianness. IEEE-754 float bits follow the
 * same order.
 */
class ByteWriter {
   public:
	void u8(uint8_t value) {
		m_data.push_back(value);
	}

	void u16(uint16_t value) {
		m_data.push_back(static_cast<uint8_t>(value & 0xffu));
		m_data.push_back(static_cast<uint8_t>((value >> 8) & 0xffu));
	}

	void u32(uint32_t value) {
		m_data.push_back(static_cast<uint8_t>(value & 0xffu));
		m_data.push_back(static_cast<uint8_t>((value >> 8) & 0xffu));
		m_data.push_back(static_cast<uint8_t>((value >> 16) & 0xffu));
		m_data.push_back(static_cast<uint8_t>((value >> 24) & 0xffu));
	}

	void u64(uint64_t value) {
		u32(static_cast<uint32_t>(value & 0xffffffffu));
		u32(static_cast<uint32_t>(value >> 32));
	}

	void i16(int16_t value) {
		u16(static_cast<uint16_t>(value));
	}

	void f32(float value) {
		uint32_t bits = 0;
		static_assert(sizeof(float) == 4, "float must be 32-bit IEEE-754");
		std::memcpy(&bits, &value, sizeof(bits));
		u32(bits);
	}

	void bytes(const void* data, size_t size) {
		const auto* raw = static_cast<const uint8_t*>(data);
		m_data.insert(m_data.end(), raw, raw + size);
	}

	/**
	 * Writes a u16 length and the bytes of `text`.
	 * @throws std::invalid_argument if `text` is longer than 65535 bytes.
	 */
	void str16(std::string_view text) {
		if (text.size() > 65535u) {
			throw std::invalid_argument("ByteWriter: string exceeds 65535 bytes");
		}
		u16(static_cast<uint16_t>(text.size()));
		bytes(text.data(), text.size());
	}

	void reserve(size_t bytes) {
		m_data.reserve(bytes);
	}

	const std::vector<uint8_t>& data() const {
		return m_data;
	}

	std::vector<uint8_t> take() {
		return std::move(m_data);
	}

   private:
	std::vector<uint8_t> m_data;
};

/**
 * Little-endian reader over an external buffer.
 *
 * A short or corrupt read marks the reader failed. Later reads then fail
 * without touching the output, so a caller can stop at the first false return.
 */
class ByteReader {
   public:
	ByteReader(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}

	bool ok() const {
		return m_ok;
	}
	size_t remaining() const {
		return m_ok ? m_size - m_cursor : 0;
	}
	bool exhausted() const {
		return m_ok && m_cursor == m_size;
	}

	bool u8(uint8_t& out) {
		if (!require(1)) return false;
		out = m_data[m_cursor++];
		return true;
	}

	bool u16(uint16_t& out) {
		if (!require(2)) return false;
		out = static_cast<uint16_t>(
				m_data[m_cursor] | (static_cast<uint16_t>(m_data[m_cursor + 1]) << 8));
		m_cursor += 2;
		return true;
	}

	bool u32(uint32_t& out) {
		if (!require(4)) return false;
		out = static_cast<uint32_t>(m_data[m_cursor]) |
			  (static_cast<uint32_t>(m_data[m_cursor + 1]) << 8) |
			  (static_cast<uint32_t>(m_data[m_cursor + 2]) << 16) |
			  (static_cast<uint32_t>(m_data[m_cursor + 3]) << 24);
		m_cursor += 4;
		return true;
	}

	bool u64(uint64_t& out) {
		uint32_t low = 0;
		uint32_t high = 0;
		if (!u32(low) || !u32(high)) return false;
		out = (static_cast<uint64_t>(high) << 32) | low;
		return true;
	}

	bool i16(int16_t& out) {
		uint16_t raw = 0;
		if (!u16(raw)) return false;
		out = static_cast<int16_t>(raw);
		return true;
	}

	bool f32(float& out) {
		uint32_t bits = 0;
		if (!u32(bits)) return false;
		std::memcpy(&out, &bits, sizeof(out));
		return true;
	}

	bool bytes(void* dest, size_t size) {
		if (!require(size)) return false;
		std::memcpy(dest, m_data + m_cursor, size);
		m_cursor += size;
		return true;
	}

	/**
	 * Reads a u16 length and that many bytes into `out`.
	 * Fails when the length runs past the buffer.
	 */
	bool str16(std::string& out) {
		uint16_t length = 0;
		if (!u16(length)) return false;
		if (!require(length)) return false;
		out.assign(reinterpret_cast<const char*>(m_data + m_cursor), length);
		m_cursor += length;
		return true;
	}

   private:
	bool require(size_t count) {
		if (!m_ok || count > m_size - m_cursor) {
			m_ok = false;
			return false;
		}
		return true;
	}

	const uint8_t* m_data = nullptr;
	size_t m_size = 0;
	size_t m_cursor = 0;
	bool m_ok = true;
};

}  // namespace bird

#endif	// BIRD_NETWORK_WIRE_NETBUFFER_H
