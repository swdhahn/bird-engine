#ifndef BIRD_FOLIAGE_RANGE_ALLOCATOR_H
#define BIRD_FOLIAGE_RANGE_ALLOCATOR_H

#include <cstdint>
#include <iterator>
#include <map>
#include <stdexcept>

#include "../util/Constants.h"

namespace bird {

/**
 * Hands out contiguous ranges of a growable buffer, reusing released ones.
 *
 * It tracks offsets only; the caller owns the storage and enlarges it when
 * capacity() grows. Adjacent free ranges merge, and a free range at the end
 * shrinks the capacity. allocate() and release() are O(f) and O(log f) for
 * f free ranges.
 */
class BIRD_NO_EXPORT RangeAllocator {
   public:
	/**
	 * Reserves count elements: the first free range that fits, else the end.
	 * @return Offset of the range; 0 when count is 0 (nothing is reserved).
	 */
	uint32_t allocate(uint32_t count) {
		if (count == 0) return 0;
		for (auto it = m_free.begin(); it != m_free.end(); ++it) {
			if (it->second < count) continue;
			const uint32_t offset = it->first;
			const uint32_t rest = it->second - count;
			m_free.erase(it);
			if (rest > 0) m_free.emplace(offset + count, rest);
			return offset;
		}
		const uint32_t offset = m_capacity;
		m_capacity += count;
		return offset;
	}

	/**
	 * Returns a range obtained from allocate(). A count of 0 does nothing.
	 * @throws std::logic_error when the range is not entirely allocated.
	 */
	void release(uint32_t offset, uint32_t count) {
		if (count == 0) return;
		auto next = m_free.lower_bound(offset);
		const bool overlapsNext = next != m_free.end() && offset + count > next->first;
		const bool overlapsPrevious =
				next != m_free.begin() && std::prev(next)->first + std::prev(next)->second > offset;
		if (overlapsNext || overlapsPrevious || offset + count > m_capacity) {
			throw std::logic_error("RangeAllocator::release: range is not allocated");
		}
		if (next != m_free.end() && offset + count == next->first) {
			count += next->second;
			next = m_free.erase(next);
		}
		if (next != m_free.begin()) {
			const auto previous = std::prev(next);
			if (previous->first + previous->second == offset) {
				offset = previous->first;
				count += previous->second;
				m_free.erase(previous);
			}
		}
		if (offset + count == m_capacity) {
			m_capacity = offset;
		} else {
			m_free.emplace(offset, count);
		}
	}

	/** Elements the backing buffer must hold. */
	uint32_t capacity() const {
		return m_capacity;
	}

	/** Number of separate free ranges below capacity(). */
	uint32_t freeRangeCount() const {
		return static_cast<uint32_t>(m_free.size());
	}

   private:
	/** Free ranges by offset; never adjacent, never touching the end. */
	std::map<uint32_t, uint32_t> m_free;
	uint32_t m_capacity = 0;
};

}  // namespace bird

#endif	// BIRD_FOLIAGE_RANGE_ALLOCATOR_H
