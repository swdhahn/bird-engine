#include "SpatialPartition.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace bird {

namespace {

enum class Containment : uint8_t { Outside, Intersecting, Inside };

/** A frustum whose coordinates are relative to a world position. */
struct WorldFrustum {
	const Frustum& frustum;
	const WorldVector3& origin;
};

/** Classifies a box against a frustum (conservative). */
Containment classify(const WorldFrustum& view, const WorldAABB& box) {
	if (box.isEmpty()) return Containment::Outside;
	const AABB local = box.relativeTo(view.origin);
	const Vector3 c = local.center();
	const Vector3 e = local.extents();
	bool inside = true;
	for (const Vector4& p : view.frustum.planes) {
		const float radius = e.x * std::abs(p.x) + e.y * std::abs(p.y) + e.z * std::abs(p.z);
		const float distance = p.x * c.x + p.y * c.y + p.z * c.z + p.w;
		if (distance < -radius) return Containment::Outside;
		if (distance < radius) inside = false;
	}
	return inside ? Containment::Inside : Containment::Intersecting;
}

/** Classifies a box against a query box. */
Containment classify(const WorldAABB& query, const WorldAABB& box) {
	if (box.isEmpty() || query.isEmpty()) return Containment::Outside;
	if (box.max.x < query.min.x || box.min.x > query.max.x || box.max.y < query.min.y ||
			box.min.y > query.max.y || box.max.z < query.min.z || box.min.z > query.max.z) {
		return Containment::Outside;
	}
	const bool inside = box.min.x >= query.min.x && box.max.x <= query.max.x &&
						box.min.y >= query.min.y && box.max.y <= query.max.y &&
						box.min.z >= query.min.z && box.max.z <= query.max.z;
	return inside ? Containment::Inside : Containment::Intersecting;
}

/** Integer division rounding toward negative infinity. */
int32_t floorDiv(int32_t value, int32_t divisor) {
	int32_t q = value / divisor;
	if ((value % divisor != 0) && ((value < 0) != (divisor < 0))) q--;
	return q;
}

constexpr double kMaxCellCoordinate = static_cast<double>(1 << 26);

void validate(const SpatialPartitionSettings& settings) {
	if (!(settings.baseCellSize > 0.0f) || !std::isfinite(settings.baseCellSize)) {
		throw std::invalid_argument("SpatialPartition: baseCellSize must be positive and finite");
	}
	if (settings.levels < 1 || settings.levels > 8) {
		throw std::invalid_argument("SpatialPartition: levels must be within [1, 8]");
	}
	if (settings.levelRatio < 2 || settings.levelRatio > 16) {
		throw std::invalid_argument("SpatialPartition: levelRatio must be within [2, 16]");
	}
}

}  // namespace

std::unique_ptr<SpatialPartition> SpatialPartition::create(
		const SpatialPartitionSettings& settings) {
	validate(settings);
	switch (settings.kind) {
		case SpatialPartitionKind::Flat:
			return std::make_unique<FlatSpatialPartition>(settings);
		case SpatialPartitionKind::HashedGrid:
			return std::make_unique<HashedGridSpatialPartition>(settings);
	}
	throw std::invalid_argument("SpatialPartition: unknown partition kind");
}

// ---------------------------------------------------------------- Flat ----

FlatSpatialPartition::FlatSpatialPartition(const SpatialPartitionSettings& settings)
	: SpatialPartition(settings) {}

FlatSpatialPartition::Proxy& FlatSpatialPartition::proxy(SpatialProxyId id) {
	if (id >= m_proxies.size() || m_proxies[id].payload == nullptr) {
		throw std::out_of_range("FlatSpatialPartition: unknown proxy " + std::to_string(id));
	}
	return m_proxies[id];
}

SpatialProxyId FlatSpatialPartition::insert(
		const WorldAABB& bounds, void* payload, uint32_t weight) {
	if (payload == nullptr) {
		throw std::invalid_argument("SpatialPartition::insert: payload must not be null");
	}
	SpatialProxyId id;
	if (!m_free.empty()) {
		id = m_free.back();
		m_free.pop_back();
	} else {
		id = static_cast<SpatialProxyId>(m_proxies.size());
		m_proxies.emplace_back();
	}
	m_proxies[id] = Proxy{bounds, payload, weight};
	m_live++;
	return id;
}

void FlatSpatialPartition::update(SpatialProxyId id, const WorldAABB& bounds) {
	proxy(id).bounds = bounds;
}

void FlatSpatialPartition::remove(SpatialProxyId id) {
	proxy(id) = Proxy{};
	m_free.push_back(id);
	m_live--;
}

SpatialQueryStats FlatSpatialPartition::queryFrustum(
		const Frustum& frustum, const WorldVector3& origin, std::vector<void*>& out) const {
	SpatialQueryStats stats;
	for (const Proxy& p : m_proxies) {
		if (p.payload == nullptr) continue;
		stats.proxiesTested++;
		if (frustum.intersects(p.bounds.relativeTo(origin))) {
			out.push_back(p.payload);
			stats.proxiesReturned++;
		} else {
			stats.weightRejected += p.weight;
		}
	}
	return stats;
}

SpatialQueryStats FlatSpatialPartition::queryBox(
		const WorldAABB& box, std::vector<void*>& out) const {
	SpatialQueryStats stats;
	for (const Proxy& p : m_proxies) {
		if (p.payload == nullptr) continue;
		stats.proxiesTested++;
		if (classify(box, p.bounds) != Containment::Outside) {
			out.push_back(p.payload);
			stats.proxiesReturned++;
		} else {
			stats.weightRejected += p.weight;
		}
	}
	return stats;
}

// ---------------------------------------------------------- HashedGrid ----

HashedGridSpatialPartition::HashedGridSpatialPartition(const SpatialPartitionSettings& settings)
	: SpatialPartition(settings) {
	validate(settings);
}

float HashedGridSpatialPartition::cellSize(uint32_t level) const {
	return m_settings.baseCellSize *
		   std::pow(static_cast<float>(m_settings.levelRatio), static_cast<float>(level));
}

uint32_t HashedGridSpatialPartition::levelForExtent(float extent) const {
	for (uint32_t level = 0; level < m_settings.levels; level++) {
		if (extent <= cellSize(level)) return level;
	}
	return m_settings.levels;
}

uint64_t HashedGridSpatialPartition::cellKey(uint32_t level, int32_t x, int32_t z) {
	return (static_cast<uint64_t>(level & 0xFFu) << 56) |
		   (static_cast<uint64_t>(static_cast<uint32_t>(x) & 0x0FFFFFFFu) << 28) |
		   static_cast<uint64_t>(static_cast<uint32_t>(z) & 0x0FFFFFFFu);
}

HashedGridSpatialPartition::Proxy& HashedGridSpatialPartition::proxy(SpatialProxyId id) {
	if (id >= m_proxies.size() || !m_proxies[id].live) {
		throw std::out_of_range("HashedGridSpatialPartition: unknown proxy " + std::to_string(id));
	}
	return m_proxies[id];
}

HashedGridSpatialPartition::Cell& HashedGridSpatialPartition::acquireCell(
		uint32_t level, int32_t x, int32_t z) {
	const uint64_t key = cellKey(level, x, z);
	auto found = m_cells.find(key);
	if (found != m_cells.end()) return found->second;
	Cell& cell = m_cells[key];
	if (level + 1 < m_settings.levels) {
		const int32_t ratio = static_cast<int32_t>(m_settings.levelRatio);
		const int32_t px = floorDiv(x, ratio);
		const int32_t pz = floorDiv(z, ratio);
		Cell& parent = acquireCell(level + 1, px, pz);
		parent.children.push_back(key);
		cell.parent = cellKey(level + 1, px, pz);
		cell.hasParent = true;
	} else {
		m_roots.push_back(key);
	}
	return cell;
}

void HashedGridSpatialPartition::expandUpward(
		uint64_t key, const WorldAABB& bounds, int32_t weightDelta) {
	for (;;) {
		Cell& cell = m_cells.at(key);
		cell.bounds.expand(bounds);
		cell.totalWeight =
				static_cast<uint32_t>(static_cast<int64_t>(cell.totalWeight) + weightDelta);
		if (!cell.hasParent) return;
		key = cell.parent;
	}
}

void HashedGridSpatialPartition::markDirtyUpward(uint64_t key) {
	for (;;) {
		auto found = m_cells.find(key);
		if (found == m_cells.end() || found->second.dirty) return;
		found->second.dirty = true;
		m_dirtyCells.push_back(key);
		if (!found->second.hasParent) return;
		key = found->second.parent;
	}
}

void HashedGridSpatialPartition::releaseCellIfEmpty(uint64_t key) {
	for (;;) {
		auto found = m_cells.find(key);
		if (found == m_cells.end()) return;
		Cell& cell = found->second;
		if (!cell.items.empty() || !cell.children.empty()) return;
		const bool hasParent = cell.hasParent;
		const uint64_t parentKey = cell.parent;
		m_cells.erase(found);
		if (!hasParent) {
			m_roots.erase(std::remove(m_roots.begin(), m_roots.end(), key), m_roots.end());
			return;
		}
		Cell& parent = m_cells.at(parentKey);
		parent.children.erase(std::remove(parent.children.begin(), parent.children.end(), key),
				parent.children.end());
		markDirtyUpward(parentKey);
		key = parentKey;
	}
}

void HashedGridSpatialPartition::place(SpatialProxyId id) {
	Proxy& p = m_proxies[id];
	const WorldAABB& b = p.bounds;
	uint32_t level = kOverflowLevel;
	int32_t x = 0;
	int32_t z = 0;
	if (!b.isEmpty()) {
		const Vector3 size = b.size();
		level = levelForExtent(std::max(size.x, size.z));
		if (level < m_settings.levels) {
			const WorldVector3 c = b.center();
			const float s = cellSize(level);
			const double fx = std::floor(c.x / s);
			const double fz = std::floor(c.z / s);
			if (!std::isfinite(fx) || !std::isfinite(fz) || std::abs(fx) > kMaxCellCoordinate ||
					std::abs(fz) > kMaxCellCoordinate) {
				level = kOverflowLevel;
			} else {
				x = static_cast<int32_t>(fx);
				z = static_cast<int32_t>(fz);
			}
		} else {
			level = kOverflowLevel;
		}
	}
	p.level = static_cast<uint8_t>(level);
	if (level == kOverflowLevel) {
		p.slot = static_cast<uint32_t>(m_overflow.size());
		m_overflow.push_back(id);
		return;
	}
	Cell& cell = acquireCell(level, x, z);
	p.cell = cellKey(level, x, z);
	p.slot = static_cast<uint32_t>(cell.items.size());
	cell.items.push_back(id);
	expandUpward(p.cell, b, static_cast<int32_t>(p.weight));
}

void HashedGridSpatialPartition::unplace(SpatialProxyId id) {
	Proxy& p = m_proxies[id];
	std::vector<SpatialProxyId>* list = nullptr;
	if (p.level == kOverflowLevel) {
		list = &m_overflow;
	} else {
		list = &m_cells.at(p.cell).items;
	}
	const SpatialProxyId moved = list->back();
	(*list)[p.slot] = moved;
	m_proxies[moved].slot = p.slot;
	list->pop_back();
	if (p.level == kOverflowLevel) return;
	expandUpward(p.cell, WorldAABB{}, -static_cast<int32_t>(p.weight));
	markDirtyUpward(p.cell);
	releaseCellIfEmpty(p.cell);
}

SpatialProxyId HashedGridSpatialPartition::insert(
		const WorldAABB& bounds, void* payload, uint32_t weight) {
	if (payload == nullptr) {
		throw std::invalid_argument("SpatialPartition::insert: payload must not be null");
	}
	SpatialProxyId id;
	if (!m_free.empty()) {
		id = m_free.back();
		m_free.pop_back();
	} else {
		id = static_cast<SpatialProxyId>(m_proxies.size());
		m_proxies.emplace_back();
	}
	Proxy& p = m_proxies[id];
	p = Proxy{};
	p.bounds = bounds;
	p.payload = payload;
	p.weight = weight;
	p.live = true;
	place(id);
	m_live++;
	return id;
}

void HashedGridSpatialPartition::update(SpatialProxyId id, const WorldAABB& bounds) {
	Proxy& p = proxy(id);
	// Same cell and level: grow the chain, and let a later refresh shrink it.
	if (!bounds.isEmpty() && p.level != kOverflowLevel) {
		const Vector3 size = bounds.size();
		const uint32_t level = levelForExtent(std::max(size.x, size.z));
		if (level == p.level) {
			const float s = cellSize(level);
			const WorldVector3 c = bounds.center();
			const double fx = std::floor(c.x / s);
			const double fz = std::floor(c.z / s);
			if (std::abs(fx) <= kMaxCellCoordinate && std::abs(fz) <= kMaxCellCoordinate &&
					cellKey(level, static_cast<int32_t>(fx), static_cast<int32_t>(fz)) == p.cell) {
				// Staying in the cell: grow the chain. The stale part of the
				// old bounds lies inside the cell's loose region, so results
				// stay conservative until the cell is next tightened.
				p.bounds = bounds;
				expandUpward(p.cell, bounds, 0);
				return;
			}
		}
	}
	unplace(id);
	p.bounds = bounds;
	place(id);
}

void HashedGridSpatialPartition::remove(SpatialProxyId id) {
	proxy(id);
	unplace(id);
	m_proxies[id] = Proxy{};
	m_free.push_back(id);
	m_live--;
}

void HashedGridSpatialPartition::recomputeBounds(Cell& cell) const {
	WorldAABB bounds;
	for (SpatialProxyId id : cell.items) bounds.expand(m_proxies[id].bounds);
	for (uint64_t child : cell.children) bounds.expand(m_cells.at(child).bounds);
	cell.bounds = bounds;
	cell.dirty = false;
}

void HashedGridSpatialPartition::refreshDirty() const {
	if (m_dirtyCells.empty()) return;
	// Finer levels first (the level is the key's top byte), so a parent
	// unions children that are already tight.
	std::sort(m_dirtyCells.begin(), m_dirtyCells.end(),
			[](uint64_t a, uint64_t b) { return (a >> 56) < (b >> 56); });
	for (uint64_t key : m_dirtyCells) {
		auto found = m_cells.find(key);
		if (found != m_cells.end() && found->second.dirty) recomputeBounds(found->second);
	}
	m_dirtyCells.clear();
}

template <typename Volume>
void HashedGridSpatialPartition::visit(const Cell& cell, const Volume& volume, bool inside,
		std::vector<void*>& out, SpatialQueryStats& stats) const {
	if (!inside) {
		stats.cellsTested++;
		const Containment c = classify(volume, cell.bounds);
		if (c == Containment::Outside) {
			stats.cellsRejected++;
			stats.weightRejected += cell.totalWeight;
			return;
		}
		inside = c == Containment::Inside;
	}
	for (SpatialProxyId id : cell.items) {
		const Proxy& p = m_proxies[id];
		if (!inside) {
			stats.proxiesTested++;
			if (classify(volume, p.bounds) == Containment::Outside) {
				stats.weightRejected += p.weight;
				continue;
			}
		}
		out.push_back(p.payload);
		stats.proxiesReturned++;
	}
	for (uint64_t child : cell.children) {
		visit(m_cells.at(child), volume, inside, out, stats);
	}
}

template <typename Volume>
SpatialQueryStats HashedGridSpatialPartition::query(
		const Volume& volume, std::vector<void*>& out) const {
	refreshDirty();
	SpatialQueryStats stats;
	for (uint64_t root : m_roots) visit(m_cells.at(root), volume, false, out, stats);
	for (SpatialProxyId id : m_overflow) {
		const Proxy& p = m_proxies[id];
		stats.proxiesTested++;
		if (classify(volume, p.bounds) == Containment::Outside) {
			stats.weightRejected += p.weight;
			continue;
		}
		out.push_back(p.payload);
		stats.proxiesReturned++;
	}
	return stats;
}

SpatialQueryStats HashedGridSpatialPartition::queryFrustum(
		const Frustum& frustum, const WorldVector3& origin, std::vector<void*>& out) const {
	return query(WorldFrustum{frustum, origin}, out);
}

SpatialQueryStats HashedGridSpatialPartition::queryBox(
		const WorldAABB& box, std::vector<void*>& out) const {
	return query(box, out);
}

}  // namespace bird
