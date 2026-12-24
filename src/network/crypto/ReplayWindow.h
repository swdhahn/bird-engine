#ifndef BIRD_NETWORK_CRYPTO_REPLAYWINDOW_H
#define BIRD_NETWORK_CRYPTO_REPLAYWINDOW_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace bird {

/**
 * Tracks the 1024 newest packet counters so that no packet is accepted twice.
 *
 * Counters start at 1. Call accepts() before decryption and commit() only
 * after authentication succeeds; a forged packet then cannot move the window.
 */
class ReplayWindow {
   public:
	static constexpr uint64_t kSize = 1024;

	/** Expands 16 wire bits to the full counter closest to the next expected one. */
	uint64_t expand(uint16_t low) const {
		const uint64_t expected = m_highest + 1;
		const auto distance = static_cast<int16_t>(
				static_cast<uint16_t>(low - static_cast<uint16_t>(expected & 0xffffu)));
		if (distance < 0 && expected < static_cast<uint64_t>(-static_cast<int64_t>(distance))) {
			return 0;  // before the first packet; accepts() refuses 0
		}
		return expected + static_cast<uint64_t>(static_cast<int64_t>(distance));
	}

	/** True when `counter` is neither a repeat nor older than the window. */
	bool accepts(uint64_t counter) const {
		if (counter == 0) return false;
		if (counter > m_highest) return true;
		if (m_highest - counter >= kSize) return false;
		return (word(counter) & bit(counter)) == 0;
	}

	/** Records an authenticated counter that accepts() approved. */
	void commit(uint64_t counter) {
		if (counter > m_highest) {
			const uint64_t advance = counter - m_highest;
			if (advance >= kSize) {
				m_words.fill(0);
			} else {
				for (uint64_t next = m_highest + 1; next <= counter; next++)
					word(next) &= ~bit(next);
			}
			m_highest = counter;
		}
		word(counter) |= bit(counter);
	}

	uint64_t highest() const {
		return m_highest;
	}

   private:
	static uint64_t bit(uint64_t counter) {
		return 1ull << (counter & 63u);
	}
	static size_t slot(uint64_t counter) {
		return static_cast<size_t>((counter % kSize) >> 6);
	}
	uint64_t& word(uint64_t counter) {
		return m_words[slot(counter)];
	}
	uint64_t word(uint64_t counter) const {
		return m_words[slot(counter)];
	}

	std::array<uint64_t, kSize / 64> m_words{};
	uint64_t m_highest = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_REPLAYWINDOW_H
