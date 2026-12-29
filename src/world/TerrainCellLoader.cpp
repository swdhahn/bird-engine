#include "TerrainCellLoader.h"

#include <algorithm>
#include <stdexcept>

#include "../scene/Scene.h"
#include "../terrain/HeightField.h"
#include "../terrain/TerrainComponent.h"
#include "../terrain/TerrainMaterial.h"
#include "../terrain/TerrainPackage.h"
#include "GroundColorMap.h"
#include "TerrainHorizonMap.h"
#include "TerrainTileSource.h"

namespace bird {

void TerrainTileSet::add(const CellCoord& coord, TerrainComponent* terrain) {
	m_tiles[coord] = terrain;
	m_changed = true;
	m_revision++;
}

void TerrainTileSet::remove(const CellCoord& coord) {
	if (m_tiles.erase(coord) == 0) return;
	m_changed = true;
	m_revision++;
}

TerrainComponent* TerrainTileSet::find(const CellCoord& coord) const {
	const auto found = m_tiles.find(coord);
	return found != m_tiles.end() ? found->second : nullptr;
}

void TerrainTileSet::updateLods(const WorldVector3& viewer) {
	if (m_tiles.empty()) return;
	const TerrainLodLayout layout = m_tiles.begin()->second->getLodLayout();
	if (!m_changed && glm::length(viewer - m_viewer) < layout.chunkSize * 0.125) return;
	m_viewer = viewer;
	m_changed = false;

	CellCoord low = m_tiles.begin()->first;
	CellCoord high = low;
	for (const auto& [coord, terrain] : m_tiles) {
		low = {std::min(low.x, coord.x), std::min(low.z, coord.z)};
		high = {std::max(high.x, coord.x), std::max(high.z, coord.z)};
	}
	const uint32_t w = static_cast<uint32_t>(high.x - low.x + 1) * layout.chunksX;
	const uint32_t h = static_cast<uint32_t>(high.z - low.z + 1) * layout.chunksZ;
	m_lods.assign(static_cast<size_t>(w) * h, TerrainLod::kAbsentChunk);
	const auto corner = [&](const CellCoord& coord) {
		return std::make_pair(static_cast<uint32_t>(coord.x - low.x) * layout.chunksX,
				static_cast<uint32_t>(coord.z - low.z) * layout.chunksZ);
	};
	for (const auto& [coord, terrain] : m_tiles) {
		const TerrainLodLayout tile = terrain->getLodLayout();
		if (tile.chunksX != layout.chunksX || tile.chunksZ != layout.chunksZ ||
				tile.chunkSize != layout.chunkSize || tile.lodLevels != layout.lodLevels) {
			throw std::logic_error("TerrainTileSet: tiles must share one chunk layout");
		}
		const auto [x, z] = corner(coord);
		const Vector2 range = terrain->getHeightRange();
		TerrainLod::levelsByDistance(tile, Vector3(viewer - terrain->getOrigin()), range.x, range.y,
				m_lods.data() + static_cast<size_t>(z) * w + x, w);
	}
	TerrainLod::constrainNeighbors(m_lods.data(), w, h);
	TerrainLodSelection selection;
	for (const auto& [coord, terrain] : m_tiles) {
		const auto [x0, z0] = corner(coord);
		selection.lods.clear();
		selection.stitchMasks.clear();
		for (uint32_t z = z0; z < z0 + layout.chunksZ; z++) {
			for (uint32_t x = x0; x < x0 + layout.chunksX; x++) {
				selection.lods.push_back(m_lods[static_cast<size_t>(z) * w + x]);
				selection.stitchMasks.push_back(TerrainLod::stitchMask(m_lods.data(), w, h, x, z));
			}
		}
		terrain->applyLods(selection);
	}
}

void TerrainTileSet::hideCovered(const TerrainTileSet& finer) {
	if (!m_changed && m_finerRevision == finer.m_revision) return;
	m_changed = false;
	m_finerRevision = finer.m_revision;
	for (const auto& [coord, terrain] : m_tiles) {
		const int32_t chunksX = static_cast<int32_t>(terrain->getChunkCountX());
		const int32_t chunksZ = static_cast<int32_t>(terrain->getChunkCountZ());
		for (int32_t z = 0; z < chunksZ; z++) {
			for (int32_t x = 0; x < chunksX; x++) {
				terrain->setChunkVisible(static_cast<uint32_t>(x), static_cast<uint32_t>(z),
						!finer.contains({coord.x * chunksX + x, coord.z * chunksZ + z}));
			}
		}
	}
}

namespace {

/** Skirt depth in sample spacings: hides steps toward finer tiles. */
constexpr float kSkirtSpacings = 2.0f;

/** A tile on its way into the scene. */
class TerrainContent : public CellContent {
   public:
	TerrainContent(const CellCoord& coord, std::shared_ptr<const TerrainTile> tile,
			std::shared_ptr<TerrainTileSet> tiles, bool fullDetail,
			std::shared_ptr<GroundColorMap> colors, std::shared_ptr<TerrainHorizonMap> horizons)
		: m_coord(coord),
		  m_tile(std::move(tile)),
		  m_settings(terrain_package::settings(m_tile->look)),
		  m_tiles(std::move(tiles)),
		  m_fullDetail(fullDetail),
		  m_colors(std::move(colors)),
		  m_horizons(std::move(horizons)) {
		if (!fullDetail) m_settings.skirtDepth = kSkirtSpacings * m_tile->heights->getSpacing();
		// A copy: the component's field may be edited while foliage reads the tile.
		m_heights = std::make_shared<HeightField>(*m_tile->heights);
		m_build = TerrainComponent::prepareBuild(*m_heights, m_settings);
		if (m_colors) m_cellColors = m_colors->cell(coord);
		if (m_horizons) m_cellHorizons = m_horizons->cell(coord);
	}

	bool activate(Scene& cell) override {
		if (m_terrain == nullptr) {
			const std::shared_ptr<TerrainMaterial> material =
					terrain_package::material(m_tile->look);
			if (m_colors) {
				m_colors->write(m_coord, m_cellColors);
				m_cellColors = {};
				material->setGroundColors(
						{m_colors->texture(0), m_colors->texture(1)}, m_colors->placement());
			}
			if (m_horizons) {
				m_horizons->write(m_coord, m_cellHorizons);
				m_cellHorizons = {};
			}
			auto terrain = _own_mk<TerrainComponent>(m_heights, material, m_settings);
			m_tile = nullptr;
			terrain->setPreparedBuild(std::move(m_build));
			terrain->setLodManaged(m_fullDetail);
			m_terrain = terrain.get();
			// Hidden until complete; coarser ground shows in the meantime.
			cell.setVisible(false);
			cell.addComponent(std::move(terrain));
			return false;
		}
		if (!m_terrain->buildNextChunk()) return false;
		cell.setVisible(true);
		m_tiles->add(m_coord, m_terrain);
		return true;
	}

	void deactivate(Scene&) override {
		m_tiles->remove(m_coord);
	}

   private:
	CellCoord m_coord;
	std::shared_ptr<const TerrainTile> m_tile;
	TerrainSettings m_settings;
	std::shared_ptr<TerrainTileSet> m_tiles;
	bool m_fullDetail;
	std::shared_ptr<GroundColorMap> m_colors;
	GroundColorMap::Cell m_cellColors;
	std::shared_ptr<TerrainHorizonMap> m_horizons;
	TerrainHorizonMap::Cell m_cellHorizons;
	std::shared_ptr<HeightField> m_heights;
	TerrainBuild m_build;
	TerrainComponent* m_terrain = nullptr;
};

}  // namespace

TerrainCellLoader::TerrainCellLoader(std::shared_ptr<const TerrainTileSource> source, size_t level,
		std::shared_ptr<TerrainTileSet> tiles, std::shared_ptr<const TerrainTileSet> finer,
		std::shared_ptr<GroundColorMap> colors, std::shared_ptr<TerrainHorizonMap> horizons)
	: m_source(std::move(source)),
	  m_level(level),
	  m_tiles(std::move(tiles)),
	  m_finer(std::move(finer)),
	  m_colors(std::move(colors)),
	  m_horizons(std::move(horizons)) {}

bool TerrainCellLoader::hasCell(const CellCoord& coord) const {
	return m_source->hasCell(m_level, coord);
}

std::unique_ptr<CellContent> TerrainCellLoader::load(
		const CellCoord& coord, const CancellationToken& token) const {
	std::shared_ptr<const TerrainTile> tile = m_source->tile(m_level, coord);
	if (token.isCancelled()) return nullptr;
	return std::make_unique<TerrainContent>(
			coord, std::move(tile), m_tiles, m_finer == nullptr, m_colors, m_horizons);
}

void TerrainCellLoader::update(const WorldVector3& viewer) {
	if (m_finer == nullptr) {
		m_tiles->updateLods(viewer);
	} else {
		m_tiles->hideCovered(*m_finer);
	}
}

}  // namespace bird
