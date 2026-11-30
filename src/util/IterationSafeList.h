#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace bird {

/**
 * A list of non-owning pointers that tolerates mutation during iteration.
 *
 * Removing an element while a forEach() is running nulls its slot instead of
 * shifting the vector, so the running index never skips or revisits an entry
 * and a removed (possibly destroyed) element is never visited. The nulls are
 * compacted once the outermost iteration ends. Elements added during an
 * iteration are first visited by the next iteration.
 *
 * Used for process scripts, which commonly destroy themselves or their
 * neighbours inside process() (issue #27).
 */
template <typename T>
class IterationSafeList {
   public:
	/** @param item Element to append; null is ignored. */
	void add(T* item) {
		if (item != nullptr) m_items.push_back(item);
	}

	/** @param item Element to remove; absent elements are ignored. */
	void remove(T* item) {
		if (m_depth > 0) {
			std::replace(m_items.begin(), m_items.end(), item, static_cast<T*>(nullptr));
			m_needsCompaction = true;
			return;
		}
		m_items.erase(std::remove(m_items.begin(), m_items.end(), item), m_items.end());
	}

	/**
	 * Visits every element present when the call began and not removed since.
	 * @param visit Callable taking T&; may add, remove or nest forEach calls.
	 */
	template <typename Visitor>
	void forEach(Visitor&& visit) {
		DepthGuard guard{*this};
		const size_t count = m_items.size();
		for (size_t i = 0; i < count; i++) {
			if (T* item = m_items[i]) visit(*item);
		}
	}

	/** @return Live element count (excludes slots nulled mid-iteration). */
	size_t size() const {
		return static_cast<size_t>(
			std::count_if(m_items.begin(), m_items.end(), [](T* p) { return p != nullptr; }));
	}

   private:
	struct DepthGuard {
		IterationSafeList& list;
		explicit DepthGuard(IterationSafeList& l) : list(l) { ++list.m_depth; }
		~DepthGuard() {
			if (--list.m_depth == 0 && list.m_needsCompaction) {
				list.remove(nullptr);
				list.m_needsCompaction = false;
			}
		}
	};

	std::vector<T*> m_items;
	int m_depth = 0;
	bool m_needsCompaction = false;
};

}  // namespace bird
