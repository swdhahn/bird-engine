#ifndef BIRD_SPATIAL_PARTITION_H
#define BIRD_SPATIAL_PARTITION_H

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "../renders/generic/Bounds.h"
#include "../util/Constants.h"
#include "SpatialPartitionSettings.h"

namespace bird {

/** Identifies a proxy within one partition. */
using SpatialProxyId = uint32_t;
/** Returned for a proxy that does not exist. */
constexpr SpatialProxyId kInvalidSpatialProxy = 0xFFFFFFFFu;

/**
 * A derived spatial index over world-space bounds.
 *
 * The scene tree stays authoritative: a partition stores lightweight proxies
 * (bounds, an opaque payload pointer, a weight) and answers frustum, box and
 * sphere queries with the payloads whose bounds may intersect. Results are
 * conservative: every intersecting proxy is returned, and some returned
 * proxies may lie just outside the query volume.
 */
class SpatialPartition {
   public:
	virtual ~SpatialPartition() = default;

	/**
	 * Builds a partition from settings.
	 * @throws std::invalid_argument when the settings are out of range.
	 */
	BIRD_NO_EXPORT static std::unique_ptr<SpatialPartition> create(
			const SpatialPartitionSettings& settings);

	/** The settings this partition was built with. */
	const SpatialPartitionSettings& getSettings() const {
		return m_settings;
	}

	/**
	 * Adds a proxy.
	 * @param bounds World-space bounds; an empty box is stored and never returned.
	 * @param payload Caller data handed back by queries; must not be null.
	 * @param weight Count reported in SpatialQueryStats::weightRejected when
	 *        the proxy is culled along with its cell (for example, sub-meshes).
	 * @throws std::invalid_argument when payload is null.
	 */
	BIRD_NO_EXPORT virtual SpatialProxyId insert(
			const WorldAABB& bounds, void* payload, uint32_t weight = 1) = 0;

	/**
	 * Moves a proxy to new bounds. O(1) when the proxy stays in its cell.
	 * @throws std::out_of_range when the id is not a live proxy.
	 */
	BIRD_NO_EXPORT virtual void update(SpatialProxyId id, const WorldAABB& bounds) = 0;

	/**
	 * Removes a proxy.
	 * @throws std::out_of_range when the id is not a live proxy.
	 */
	BIRD_NO_EXPORT virtual void remove(SpatialProxyId id) = 0;

	/**
	 * Appends the payload of every proxy that may intersect the frustum.
	 * @param origin World position the frustum's coordinates are relative to.
	 */
	BIRD_NO_EXPORT virtual SpatialQueryStats queryFrustum(
			const Frustum& frustum, const WorldVector3& origin, std::vector<void*>& out) const = 0;

	/** Appends the payload of every proxy that may intersect the box. */
	BIRD_NO_EXPORT virtual SpatialQueryStats queryBox(
			const WorldAABB& box, std::vector<void*>& out) const = 0;

	/** Number of live proxies. */
	virtual uint32_t getProxyCount() const = 0;

	/** Number of non-empty cells (zero for a flat partition). */
	virtual uint32_t getCellCount() const = 0;

   protected:
	explicit SpatialPartition(const SpatialPartitionSettings& settings) : m_settings(settings) {}

	SpatialPartitionSettings m_settings;
};

/** O(n) reference partition: every query tests every proxy. */
class FlatSpatialPartition final : public SpatialPartition {
   public:
	BIRD_NO_EXPORT explicit FlatSpatialPartition(const SpatialPartitionSettings& settings);

	BIRD_NO_EXPORT SpatialProxyId insert(
			const WorldAABB& bounds, void* payload, uint32_t weight = 1) override;
	BIRD_NO_EXPORT void update(SpatialProxyId id, const WorldAABB& bounds) override;
	BIRD_NO_EXPORT void remove(SpatialProxyId id) override;
	BIRD_NO_EXPORT SpatialQueryStats queryFrustum(const Frustum& frustum,
			const WorldVector3& origin, std::vector<void*>& out) const override;
	BIRD_NO_EXPORT SpatialQueryStats queryBox(
			const WorldAABB& box, std::vector<void*>& out) const override;
	uint32_t getProxyCount() const override {
		return m_live;
	}
	uint32_t getCellCount() const override {
		return 0;
	}

   private:
	struct Proxy {
		WorldAABB bounds;
		void* payload = nullptr;
		uint32_t weight = 0;
	};
	Proxy& proxy(SpatialProxyId id);

	std::vector<Proxy> m_proxies;
	std::vector<SpatialProxyId> m_free;
	uint32_t m_live = 0;
};

/**
 * Loose, multi-level hashed grid on the XZ plane.
 *
 * A proxy belongs to the finest level whose cell size is at least the larger
 * of its X and Z extents, in the cell holding its center; a cell's loose
 * region therefore spans twice its size, and its stored bounds are the
 * union of its proxies and child cells. Cells link to the coarser cell
 * containing them, so a query tests coarse cells first and skips whole
 * subtrees: O(c + k) for c cells visited and k proxies returned. Proxies
 * larger than the coarsest level are kept in an overflow list.
 *
 * Bounds only grow while proxies move within a cell; a cell that loses a
 * proxy is marked dirty and its bounds are recomputed lazily before the
 * next query, so results remain conservative and tight over time.
 */
class HashedGridSpatialPartition final : public SpatialPartition {
   public:
	/** @throws std::invalid_argument when the settings are out of range. */
	BIRD_NO_EXPORT explicit HashedGridSpatialPartition(const SpatialPartitionSettings& settings);

	BIRD_NO_EXPORT SpatialProxyId insert(
			const WorldAABB& bounds, void* payload, uint32_t weight = 1) override;
	BIRD_NO_EXPORT void update(SpatialProxyId id, const WorldAABB& bounds) override;
	BIRD_NO_EXPORT void remove(SpatialProxyId id) override;
	BIRD_NO_EXPORT SpatialQueryStats queryFrustum(const Frustum& frustum,
			const WorldVector3& origin, std::vector<void*>& out) const override;
	BIRD_NO_EXPORT SpatialQueryStats queryBox(
			const WorldAABB& box, std::vector<void*>& out) const override;
	uint32_t getProxyCount() const override {
		return m_live;
	}
	uint32_t getCellCount() const override {
		return static_cast<uint32_t>(m_cells.size());
	}

	/** Level a footprint of the given XZ extent lands in; levels() for overflow. */
	BIRD_NO_EXPORT uint32_t levelForExtent(float extent) const;

	/** Packs a level and integer cell coordinates into one hash key. */
	BIRD_NO_EXPORT static uint64_t cellKey(uint32_t level, int32_t x, int32_t z);

   private:
	static constexpr uint32_t kOverflowLevel = 0xFFu;

	struct Proxy {
		WorldAABB bounds;
		void* payload = nullptr;
		uint32_t weight = 0;
		uint64_t cell = 0;
		/** Index inside the owning cell's item list (or the overflow list). */
		uint32_t slot = 0;
		uint8_t level = 0;
		bool live = false;
	};
	struct Cell {
		WorldAABB bounds;
		std::vector<SpatialProxyId> items;
		std::vector<uint64_t> children;
		uint64_t parent = 0;
		bool hasParent = false;
		/** Proxies at or beneath this cell. */
		uint32_t totalWeight = 0;
		bool dirty = false;
	};

	Proxy& proxy(SpatialProxyId id);
	void place(SpatialProxyId id);
	void unplace(SpatialProxyId id);
	Cell& acquireCell(uint32_t level, int32_t x, int32_t z);
	void releaseCellIfEmpty(uint64_t key);
	void expandUpward(uint64_t key, const WorldAABB& bounds, int32_t weightDelta);
	void markDirtyUpward(uint64_t key);
	void refreshDirty() const;
	void recomputeBounds(Cell& cell) const;

	template <typename Volume>
	SpatialQueryStats query(const Volume& volume, std::vector<void*>& out) const;
	template <typename Volume>
	void visit(const Cell& cell, const Volume& volume, bool inside, std::vector<void*>& out,
			SpatialQueryStats& stats) const;

	float cellSize(uint32_t level) const;

	std::vector<Proxy> m_proxies;
	std::vector<SpatialProxyId> m_free;
	std::vector<SpatialProxyId> m_overflow;
	mutable std::unordered_map<uint64_t, Cell> m_cells;
	/** Coarsest-level cells: the roots every query starts from. */
	std::vector<uint64_t> m_roots;
	/** Cells whose bounds may have shrunk; recomputed before the next query. */
	mutable std::vector<uint64_t> m_dirtyCells;
	uint32_t m_live = 0;
};

}  // namespace bird

#endif	// BIRD_SPATIAL_PARTITION_H
