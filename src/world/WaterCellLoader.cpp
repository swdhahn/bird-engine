#include "WaterCellLoader.h"

#include <array>
#include <cmath>
#include <utility>

#include "../renders/generic/MeshArrays.h"
#include "../renders/generic/ShaderMaterial.h"
#include "../scene/Scene.h"
#include "../scene/components/MeshComponent.h"
#include "TerrainTileSource.h"

namespace bird {

namespace {

/** Edge in meters of the squares, of two triangles each, near rivers and lakes and at sea. */
constexpr double kFine = 2.0;
constexpr double kCoarse = 4.0;
/** How far corners stray from a regular grid, in squares. */
constexpr double kStray = 0.25;
/** Meters above the water up to which the sheet continues into the ground. */
constexpr float kMargin = 0.5f;

/** A number in [-1, 1) that depends on a point of the world alone. */
double strayAt(int64_t x, int64_t z, uint64_t salt) {
	uint64_t h = static_cast<uint64_t>(x) * 0x9e3779b97f4a7c15ull ^
				 static_cast<uint64_t>(z) * 0xc2b2ae3d27d4eb4full ^ salt * 0x165667b19e3779f9ull;
	h = (h ^ (h >> 31)) * 0xbf58476d1ce4e5b9ull;
	h ^= h >> 29;
	return static_cast<double>(h >> 11) * 0x1.0p-52 - 1.0;
}

class SheetBuilder {
   public:
	SheetBuilder(const TerrainGenerator& ground, const WorldVector2& corner, double cellSize)
		: m_ground(ground), m_corner(corner) {
		const auto isFine = [&](double x, double z) {
			const WorldVector2 low = corner + WorldVector2(x, z) * cellSize;
			return ground.hasInlandWater(low, low + cellSize);
		};
		m_fine = isFine(0.0, 0.0);
		m_spacing = m_fine ? kFine : kCoarse;
		m_quads = static_cast<uint32_t>(std::lround(cellSize / m_spacing));
		if (m_fine) {
			m_stitched = {!isFine(-1.0, 0.0), !isFine(1.0, 0.0), !isFine(0.0, -1.0),
					!isFine(0.0, 1.0)};
		}
		sample();
	}

	WaterSheet build() {
		m_vertices.assign(m_positions.size(), kNone);
		for (uint32_t z = 0; z < m_quads; z++) {
			for (uint32_t x = 0; x < m_quads; x++) {
				const uint32_t nw = node(x, z), ne = node(x + 1, z);
				const uint32_t sw = node(x, z + 1), se = node(x + 1, z + 1);
				if (!(wet(nw) || wet(ne) || wet(sw) || wet(se))) continue;
				// Turning every other diagonal hides the grid.
				if ((x + z) % 2 == 0) {
					addTriangle(nw, sw, ne);
					addTriangle(ne, sw, se);
				} else {
					addTriangle(nw, sw, se);
					addTriangle(nw, se, ne);
				}
			}
		}
		return std::move(m_sheet);
	}

   private:
	static constexpr uint32_t kNone = UINT32_MAX;

	/** Where the corners lie, relative to the cell, and the ground beneath them. */
	void sample() {
		const uint32_t row = m_quads + 1;
		std::vector<WorldVector2> world;
		world.reserve(size_t{row} * row);
		const int64_t firstX = std::llround(m_corner.x / kFine);
		const int64_t firstZ = std::llround(m_corner.y / kFine);
		const auto step = static_cast<int64_t>(m_spacing / kFine);
		for (uint32_t z = 0; z < row; z++) {
			for (uint32_t x = 0; x < row; x++) {
				// Corners on the cell's edge stay on it, and stray as either neighbor expects.
				const bool onX = x == 0 || x == m_quads, onZ = z == 0 || z == m_quads;
				const bool shared = (onX && z % 2 == 0) || (onZ && x % 2 == 0);
				const double stray = kStray * (shared ? kCoarse : m_spacing);
				const int64_t gx = firstX + x * step, gz = firstZ + z * step;
				const WorldVector2 local(x * m_spacing + (onX ? 0.0 : stray * strayAt(gx, gz, 1)),
						z * m_spacing + (onZ ? 0.0 : stray * strayAt(gx, gz, 2)));
				m_positions.push_back(local);
				world.push_back(m_corner + local);
			}
		}
		m_heights.resize(world.size());
		m_ground.heights(world.data(), world.size(), m_heights.data());
		m_water.reserve(world.size());
		for (const WorldVector2& position : world) {
			m_water.push_back(m_ground.waterSurfaceAt(position));
		}
	}

	/** The corner to use: beside a coarse sheet, every other one gives way to the one before. */
	uint32_t node(uint32_t x, uint32_t z) const {
		const auto [west, east, north, south] = m_stitched;
		if ((west && x == 0) || (east && x == m_quads)) z -= z % 2;
		if ((north && z == 0) || (south && z == m_quads)) x -= x % 2;
		return z * (m_quads + 1) + x;
	}

	bool wet(uint32_t node) const {
		return m_heights[node] < m_water[node].level + kMargin;
	}

	void addTriangle(uint32_t a, uint32_t b, uint32_t c) {
		if (a == b || b == c || c == a) return;
		for (const uint32_t node : {a, b, c}) m_sheet.indices.push_back(vertex(node));
	}

	uint32_t vertex(uint32_t node) {
		uint32_t& index = m_vertices[node];
		if (index == kNone) {
			index = static_cast<uint32_t>(m_sheet.positions.size() / 3);
			const WaterSurface& water = m_water[node];
			const auto x = static_cast<float>(m_positions[node].x);
			const auto z = static_cast<float>(m_positions[node].y);
			m_sheet.positions.insert(m_sheet.positions.end(), {x, water.level, z});
			m_sheet.currents.insert(
					m_sheet.currents.end(), {water.current.x, water.sea, water.current.y});
			m_sheet.textureCoords.insert(
					m_sheet.textureCoords.end(), {water.level - m_heights[node], 0.0f});
			const RiverPlace& river = water.river;
			m_sheet.places.insert(m_sheet.places.end(),
					{river.along, river.across, river.heading.x, river.heading.y});
		}
		return index;
	}

	const TerrainGenerator& m_ground;
	WorldVector2 m_corner;
	bool m_fine = false;
	/** Edges toward smaller and larger x, then z, with a coarse sheet beyond. */
	std::array<bool, 4> m_stitched{};
	double m_spacing = kCoarse;
	uint32_t m_quads = 0;
	std::vector<WorldVector2> m_positions;
	std::vector<float> m_heights;
	std::vector<WaterSurface> m_water;
	std::vector<uint32_t> m_vertices;
	WaterSheet m_sheet;
};

class WaterContent : public CellContent {
   public:
	WaterContent(WaterSheet sheet, std::shared_ptr<Material> material)
		: m_sheet(std::move(sheet)), m_material(std::move(material)) {}

	bool activate(Scene& cell) override {
		if (m_sheet.indices.empty()) return true;
		cell.addComponent(_own_mk<MeshComponent>(createMeshFromArrays(m_sheet.positions,
				m_sheet.indices, m_material, m_sheet.currents, m_sheet.textureCoords, m_sheet.places)));
		m_sheet = {};
		return true;
	}

   private:
	WaterSheet m_sheet;
	std::shared_ptr<Material> m_material;
};

std::shared_ptr<ShaderMaterial> waterMaterial() {
	auto material = ShaderMaterial::create("assets/shaders/water.frag");
	material->setVertexShader("assets/shaders/water.vert");
	// Seen from below as well, by whoever walks on the bottom.
	material->setBlendMode(BlendMode::Transparent).setDoubleSided(true);
	// Swimmers' eyes are close to it.
	material->setNearClipped(false);
	return material;
}

}  // namespace

WaterSheet buildWaterSheet(
		const TerrainGenerator& ground, const WorldVector2& corner, double cellSize) {
	return SheetBuilder(ground, corner, cellSize).build();
}

WaterCellLoader::WaterCellLoader(std::shared_ptr<const TerrainTileSource> source,
		const WorldGrid& grid, std::unordered_set<CellCoord, CellCoordHash> authored)
	: m_source(std::move(source)),
	  m_grid(grid),
	  m_authored(std::move(authored)),
	  m_material(waterMaterial()) {
}

bool WaterCellLoader::hasCell(const CellCoord& coord) const {
	return m_authored.count(coord) == 0;
}

std::unique_ptr<CellContent> WaterCellLoader::load(
		const CellCoord& coord, const CancellationToken& /*token*/) const {
	const WorldVector3 corner = m_grid.cellOrigin(coord);
	return std::make_unique<WaterContent>(
			buildWaterSheet(*m_source->generator(), {corner.x, corner.z}, m_grid.cellSize),
			m_material);
}

}  // namespace bird
