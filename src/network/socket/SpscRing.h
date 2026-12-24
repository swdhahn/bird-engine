#ifndef BIRD_NETWORK_SOCKET_SPSCRING_H
#define BIRD_NETWORK_SOCKET_SPSCRING_H

#include <atomic>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace bird {

/**
 * Lock-free queue of fixed size between exactly one producing and one
 * consuming thread. Both work on slots in place, so nothing is allocated or
 * copied after construction.
 */
template <typename T>
class SpscRing {
   public:
	/** @throws std::invalid_argument unless `capacity` is a power of two. */
	explicit SpscRing(size_t capacity) : m_slots(capacity) {
		if (capacity == 0 || (capacity & (capacity - 1)) != 0) {
			throw std::invalid_argument("SpscRing: capacity must be a power of two");
		}
	}

	/** Producer: the slot to fill, or null while the ring is full. */
	T* back() {
		const size_t tail = m_tail.load(std::memory_order_relaxed);
		const bool full = tail - m_head.load(std::memory_order_acquire) == m_slots.size();
		return full ? nullptr : &m_slots[tail & (m_slots.size() - 1)];
	}
	/** Producer: hands over the slot from back(). */
	void push() {
		m_tail.store(m_tail.load(std::memory_order_relaxed) + 1, std::memory_order_release);
	}

	/** Consumer: the oldest filled slot, or null while the ring is empty. */
	const T* front() const {
		const size_t head = m_head.load(std::memory_order_relaxed);
		const bool empty = head == m_tail.load(std::memory_order_acquire);
		return empty ? nullptr : &m_slots[head & (m_slots.size() - 1)];
	}
	/** Consumer: releases the slot from front(). */
	void pop() {
		m_head.store(m_head.load(std::memory_order_relaxed) + 1, std::memory_order_release);
	}

   private:
	std::vector<T> m_slots;
	// Apart, so that the threads do not contend for one cache line.
	alignas(64) std::atomic<size_t> m_head{0};
	alignas(64) std::atomic<size_t> m_tail{0};
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_SPSCRING_H
