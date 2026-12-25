#ifndef BIRD_VK_DELETION_QUEUE_H
#define BIRD_VK_DELETION_QUEUE_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>

namespace bird::vk {

/**
 * Holds what the GPU may still read until the submission that last used it
 * has finished.
 */
class VKDeletionQueue {
   public:
	/**
	 * Queues a destruction. O(1).
	 * @param submission Never smaller than in the previous call.
	 */
	void push(uint64_t submission, std::function<void()> destroy) {
		m_entries.push_back({submission, std::move(destroy)});
	}
	/** Destroys everything whose submission is at most `completed`, in order. */
	void collect(uint64_t completed) {
		while (!m_entries.empty() && m_entries.front().submission <= completed) {
			const std::function<void()> destroy = std::move(m_entries.front().destroy);
			m_entries.pop_front();
			destroy();
		}
	}
	size_t size() const {
		return m_entries.size();
	}

   private:
	struct Entry {
		uint64_t submission;
		std::function<void()> destroy;
	};
	std::deque<Entry> m_entries;
};

}  // namespace bird::vk

#endif	// BIRD_VK_DELETION_QUEUE_H
