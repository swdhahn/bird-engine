#include "TerrainHorizonMap.h"

#include <algorithm>
#include <cmath>

#include "../renders/generic/Texture.h"
#include "../terrain/TerrainGenerator.h"

namespace bird {

namespace terrain_horizon {

namespace {

constexpr double kPi = 3.14159265358979323846;

/**
 * Distances in meters at which the ground is sampled along each direction:
 * every texel close by, then farther apart, where only hills still rise
 * high enough to matter.
 */
constexpr std::array<float, 18> kSteps = {8.0f,	  16.0f,  24.0f,  32.0f,  48.0f,  64.0f,
										  80.0f,  96.0f,  128.0f, 160.0f, 192.0f, 256.0f,
										  320.0f, 384.0f, 512.0f, 640.0f, 768.0f, 1024.0f};

/**
 * Meters the point is raised above the ground it stands on, so that the
 * filtered heights of a flat or evenly sloping neighborhood do not hide it.
 */
constexpr float kEyeHeight = 0.5f;

}  // namespace

std::array<float, kDirections> horizonAngles(const HeightSampler& heightAt, double x, double z) {
	const float eye = heightAt(x, z) + kEyeHeight;
	std::array<float, kDirections> angles{};
	for (uint32_t k = 0; k < kDirections; k++) {
		const double azimuth = k * (2.0 * kPi / kDirections);
		const double dx = std::cos(azimuth);
		const double dz = std::sin(azimuth);
		float steepest = 0.0f;  // tangent of the highest elevation so far
		for (float distance : kSteps) {
			const float rise = heightAt(x + dx * distance, z + dz * distance) - eye;
			steepest = std::max(steepest, rise / distance);
		}
		angles[k] = std::atan(steepest);
	}
	return angles;
}

float maxDistance() {
	return kSteps.back();
}

uint8_t encodeAngle(float radians) {
	const double fraction = std::clamp(radians / (0.5 * kPi), 0.0, 1.0);
	return static_cast<uint8_t>(fraction * 255.0 + 0.5);
}

}  // namespace terrain_horizon

namespace {

/** Meters to a texel: hills rise and fall over tens of meters at least. */
constexpr double kTexelSize = 8.0;
/** Cells beyond the load radius that may still be loaded, on either side. */
constexpr double kSpareCells = 4.0;

uint32_t cellsAcross(double radius, double cellSize) {
	const double needed = 2.0 * (std::ceil(radius * 1.25 / cellSize) + kSpareCells);
	uint32_t cells = 1;
	while (cells < needed) cells *= 2;
	return cells;
}

/**
 * Heights on a square lattice, filled with one call to the generator and
 * read with bilinear filtering.
 */
class HeightLattice {
   public:
	HeightLattice(const TerrainGenerator& generator, double x0, double z0, double spacing,
			uint32_t count)
		: m_x0(x0), m_z0(z0), m_spacing(spacing), m_count(count) {
		std::vector<WorldVector2> positions;
		positions.reserve(static_cast<size_t>(count) * count);
		for (uint32_t j = 0; j < count; j++) {
			for (uint32_t i = 0; i < count; i++) {
				positions.push_back({x0 + i * spacing, z0 + j * spacing});
			}
		}
		m_heights.resize(positions.size());
		generator.heights(positions.data(), positions.size(), m_heights.data());
	}

	/** Whether (x, z) lies inside, with a margin of a lattice spacing. */
	bool covers(double x, double z) const {
		const double extent = (m_count - 2) * m_spacing;
		return x >= m_x0 + m_spacing && z >= m_z0 + m_spacing && x <= m_x0 + extent &&
			   z <= m_z0 + extent;
	}

	float at(double x, double z) const {
		const double u = std::clamp((x - m_x0) / m_spacing, 0.0, m_count - 1.001);
		const double v = std::clamp((z - m_z0) / m_spacing, 0.0, m_count - 1.001);
		const uint32_t i = static_cast<uint32_t>(u);
		const uint32_t j = static_cast<uint32_t>(v);
		const float fu = static_cast<float>(u - i);
		const float fv = static_cast<float>(v - j);
		const auto h = [this](uint32_t a, uint32_t b) {
			return m_heights[static_cast<size_t>(b) * m_count + a];
		};
		const float low = h(i, j) + (h(i + 1, j) - h(i, j)) * fu;
		const float high = h(i, j + 1) + (h(i + 1, j + 1) - h(i, j + 1)) * fu;
		return low + (high - low) * fv;
	}

   private:
	double m_x0;
	double m_z0;
	double m_spacing;
	uint32_t m_count;
	std::vector<float> m_heights;
};

}  // namespace

TerrainHorizonMap::TerrainHorizonMap(
		const TerrainGenerator& generator, const WorldGrid& grid, float radius)
	: m_generator(generator),
	  m_grid(grid),
	  m_cellTexels(static_cast<uint32_t>(
			  std::clamp(std::round(grid.cellSize / kTexelSize), 1.0, 64.0))),
	  m_cells(cellsAcross(radius, grid.cellSize)) {}

TerrainHorizonMap::Cell TerrainHorizonMap::cell(const CellCoord& coord) const {
	const WorldVector3 corner = m_grid.cellOrigin(coord);
	const double size = m_grid.cellSize;
	const double step = size / m_cellTexels;
	// Finely around the cell, as far as the fine steps of horizonAngles()
	// reach; coarsely beyond, as far as it looks at all.
	const double nearMargin = 128.0 + step;
	const HeightLattice nearby(m_generator, corner.x - nearMargin, corner.z - nearMargin, step,
			static_cast<uint32_t>(std::ceil((size + 2.0 * nearMargin) / step)) + 1);
	const double farSpacing = 32.0;
	const double farMargin = terrain_horizon::maxDistance() + 2.0 * farSpacing;
	const HeightLattice distant(m_generator, corner.x - farMargin, corner.z - farMargin,
			farSpacing,
			static_cast<uint32_t>(std::ceil((size + 2.0 * farMargin) / farSpacing)) + 1);
	const terrain_horizon::HeightSampler heightAt = [&](double x, double z) {
		return nearby.covers(x, z) ? nearby.at(x, z) : distant.at(x, z);
	};

	const size_t rowBytes = static_cast<size_t>(m_cellTexels) * 4;
	Cell horizons(rowBytes * m_cellTexels * 2);
	uint8_t* lower = horizons.data();
	uint8_t* upper = horizons.data() + rowBytes * m_cellTexels;
	for (uint32_t z = 0; z < m_cellTexels; z++) {
		for (uint32_t x = 0; x < m_cellTexels; x++) {
			const std::array<float, terrain_horizon::kDirections> angles =
					terrain_horizon::horizonAngles(
							heightAt, corner.x + (x + 0.5) * step, corner.z + (z + 0.5) * step);
			const size_t texel = z * rowBytes + x * 4;
			for (uint32_t k = 0; k < 4; k++) {
				lower[texel + k] = terrain_horizon::encodeAngle(angles[k]);
				upper[texel + k] = terrain_horizon::encodeAngle(angles[k + 4]);
			}
		}
	}
	return horizons;
}

void TerrainHorizonMap::write(const CellCoord& coord, const Cell& horizons) {
	// A power of two, so this is right for negative cells too.
	const auto place = [this](int32_t cell) {
		return (static_cast<uint32_t>(cell) & (m_cells - 1)) * m_cellTexels;
	};
	const size_t half = static_cast<size_t>(m_cellTexels) * m_cellTexels * 4;
	texture()->updateRegion(
			place(coord.x), place(coord.z), m_cellTexels, m_cellTexels, horizons.data());
	texture()->updateRegion(place(coord.x), texels() + place(coord.z), m_cellTexels,
			m_cellTexels, horizons.data() + half);
}

const std::shared_ptr<Texture>& TerrainHorizonMap::texture() {
	if (!m_texture) create();
	return m_texture;
}

void TerrainHorizonMap::create() {
	const size_t bytes = static_cast<size_t>(texels()) * texels() * 2 * 4;
	// Flat ground until a cell arrives. The texture takes ownership.
	auto* pixels = new uint8_t[bytes]();
	m_texture = TextureBuilder(pixels, texels(), texels() * 2, FORMAT_8RGBA)
						.filterNearest()
						.build();
}

Vector4 TerrainHorizonMap::placement() const {
	return {1.0 / (m_grid.cellSize * m_cells), m_grid.origin.x, m_grid.origin.z, 0.0};
}

}  // namespace bird
