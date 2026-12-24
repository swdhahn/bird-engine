#ifndef BIRD_WORLD_WORLDGRID_H
#define BIRD_WORLD_WORLDGRID_H

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <stdexcept>

#include "../util/Math.h"

namespace bird {

/** Column and row of a square world cell. */
struct CellCoord {
	int32_t x = 0;
	int32_t z = 0;

	bool operator==(const CellCoord& other) const {
		return x == other.x && z == other.z;
	}
	bool operator!=(const CellCoord& other) const {
		return !(*this == other);
	}
};

struct CellCoordHash {
	size_t operator()(const CellCoord& coord) const {
		return std::hash<uint64_t>()((static_cast<uint64_t>(static_cast<uint32_t>(coord.x)) << 32) |
									 static_cast<uint32_t>(coord.z));
	}
};

/** Divides the XZ plane into square cells; cell (0, 0) starts at the origin. */
struct WorldGrid {
	WorldVector3 origin{0.0};
	double cellSize = 256.0;

	/** @throws std::out_of_range for a position no 32-bit cell can name. */
	CellCoord cellAt(const WorldVector3& position) const {
		return {index(position.x - origin.x), index(position.z - origin.z)};
	}

	/** World position of a cell's minimum corner, at the grid origin's height. */
	WorldVector3 cellOrigin(const CellCoord& coord) const {
		return origin + WorldVector3(coord.x * cellSize, 0.0, coord.z * cellSize);
	}

	/** Horizontal distance from a point to the nearest point of a cell. */
	double distanceTo(const CellCoord& coord, const WorldVector3& point) const {
		const WorldVector3 low = cellOrigin(coord);
		const double dx = std::max({low.x - point.x, 0.0, point.x - low.x - cellSize});
		const double dz = std::max({low.z - point.z, 0.0, point.z - low.z - cellSize});
		return std::sqrt(dx * dx + dz * dz);
	}

   private:
	int32_t index(double offset) const {
		const double cell = std::floor(offset / cellSize);
		if (!(std::abs(cell) < static_cast<double>(std::numeric_limits<int32_t>::max()))) {
			throw std::out_of_range("WorldGrid::cellAt: position lies outside the grid");
		}
		return static_cast<int32_t>(cell);
	}
};

}  // namespace bird

#endif	// BIRD_WORLD_WORLDGRID_H
