#ifndef BIRD_SPATIAL_PARTITION_SETTINGS_H
#define BIRD_SPATIAL_PARTITION_SETTINGS_H

#include <cstdint>

namespace bird {

/** The acceleration structure a Scene indexes its renderables with. */
enum class SpatialPartitionKind : uint8_t {
	/** Every proxy tested linearly: small scenes and reference results. */
	Flat = 0,
	/**
	 * Loose hashed grid on the XZ plane with several cell sizes; each proxy
	 * lands in the finest level whose cell encloses its footprint. The
	 * default, suited to open worlds, terrain, props and foliage.
	 */
	HashedGrid = 1
};

/** Configuration of a scene's spatial partition. */
struct SpatialPartitionSettings {
	/** The structure to build. */
	SpatialPartitionKind kind = SpatialPartitionKind::HashedGrid;
	/** Edge length of the finest grid level, in meters. */
	float baseCellSize = 16.0f;
	/** Number of grid levels (1 to 8); level L has cells baseCellSize * ratio^L. */
	uint32_t levels = 3;
	/** Size ratio between consecutive levels (2 to 16). */
	uint32_t levelRatio = 4;

	bool operator==(const SpatialPartitionSettings& other) const {
		return kind == other.kind && baseCellSize == other.baseCellSize && levels == other.levels &&
			   levelRatio == other.levelRatio;
	}
	bool operator!=(const SpatialPartitionSettings& other) const {
		return !(*this == other);
	}
};

/** Counters of one partition query; summed into the culling statistics. */
struct SpatialQueryStats {
	/** Cells whose bounds were tested. */
	uint32_t cellsTested = 0;
	/** Cells rejected with every proxy beneath them. */
	uint32_t cellsRejected = 0;
	/** Proxies tested individually. */
	uint32_t proxiesTested = 0;
	/** Proxies returned to the caller. */
	uint32_t proxiesReturned = 0;
	/** Summed weight of proxies rejected without an individual test. */
	uint32_t weightRejected = 0;
};

}  // namespace bird

#endif	// BIRD_SPATIAL_PARTITION_SETTINGS_H
