#ifndef BIRD_NETWORK_CRYPTO_SECRETSTRING_H
#define BIRD_NETWORK_CRYPTO_SECRETSTRING_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "NetCrypto.h"

namespace bird {

/** Text that is wiped when replaced, moved from, or destroyed. */
class SecretString {
   public:
	SecretString() = default;
	/** Copies `text`; wiping the original remains the caller's duty. */
	SecretString(const std::string& text) : m_text(text) {}
	SecretString(const char* text) : m_text(text) {}
	SecretString(const SecretString&) = default;
	SecretString(SecretString&& other) : m_text(other.m_text) {
		// Copied: a moved-from std::string may keep short text in place.
		other.clear();
	}
	SecretString& operator=(const SecretString& other) {
		if (this != &other) {
			clear();
			m_text = other.m_text;
		}
		return *this;
	}
	SecretString& operator=(SecretString&& other) {
		if (this != &other) {
			*this = std::as_const(other);
			other.clear();
		}
		return *this;
	}
	~SecretString() {
		clear();
	}

	void clear() {
		wipeMemory(m_text.data(), m_text.size());
		m_text.clear();
	}
	bool empty() const {
		return m_text.empty();
	}
	/** Valid until the next change. Copies made from it are not wiped. */
	const std::string& text() const {
		return m_text;
	}

   private:
	std::string m_text;
};

/** Wipes memory before returning it to the heap. */
template <typename T>
struct WipingAllocator {
	using value_type = T;
	WipingAllocator() = default;
	template <typename U>
	WipingAllocator(const WipingAllocator<U>&) {}

	T* allocate(size_t count) {
		return std::allocator<T>().allocate(count);
	}
	void deallocate(T* data, size_t count) {
		wipeMemory(data, count * sizeof(T));
		std::allocator<T>().deallocate(data, count);
	}
	template <typename U>
	bool operator==(const WipingAllocator<U>&) const {
		return true;
	}
	template <typename U>
	bool operator!=(const WipingAllocator<U>&) const {
		return false;
	}
};

/** Bytes that may hold secrets, such as decrypted messages. */
using SecretBuffer = std::vector<uint8_t, WipingAllocator<uint8_t>>;

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_SECRETSTRING_H
