#ifndef BIRD_NETWORK_REPLICATION_INTERESTGRID_H
#define BIRD_NETWORK_REPLICATION_INTERESTGRID_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../util/Math.h"

namespace bird {

/**
 * Finds the points near a place without examining every point.
 *
 * Points are sorted into square cells of the horizontal plane. Rebuilding
 * costs O(n log n) and reuses its memory; a query costs O(log n + candidates).
 */
class InterestGrid {
   public:
	/**
	 * Replaces the contents.
	 * @param reach Farthest distance that queries need to cover.
	 * @throws std::invalid_argument unless `reach` is positive and finite.
	 */
	void rebuild(double reach, const std::vector<WorldVector3>& points);

	/**
	 * Calls `visitor(index)` for every point within `reach` of `center`, and
	 * for some beyond it: the caller compares exact distances.
	 */
	template <typename Visitor>
	void visitNear(const WorldVector3& center, Visitor visitor) const {
		const Cell middle = cellOf(center);
		for (int64_t x = middle.x - 1; x <= middle.x + 1; x++) {
			// Neighbours along z are adjacent in the sorted list.
			const Entry first{Cell{x, middle.z - 1}, 0};
			for (auto entry = std::lower_bound(m_entries.begin(), m_entries.end(), first);
					entry != m_entries.end() && entry->cell.x == x && entry->cell.z <= middle.z + 1;
					++entry) {
				visitor(entry->index);
			}
		}
	}

   private:
	struct Cell {
		int64_t x = 0;
		int64_t z = 0;
	};
	struct Entry {
		Cell cell;
		size_t index = 0;
		bool operator<(const Entry& other) const {
			if (cell.x != other.cell.x) return cell.x < other.cell.x;
			if (cell.z != other.cell.z) return cell.z < other.cell.z;
			return index < other.index;
		}
	};

	Cell cellOf(const WorldVector3& point) const;

	double m_cellSize = 1.0;
	std::vector<Entry> m_entries;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_INTERESTGRID_H
