#include "GroundColorMap.h"

#include <algorithm>
#include <cmath>

#include "../renders/generic/Texture.h"
#include "../terrain/TerrainGenerator.h"

namespace bird {

namespace {

/** Meters to a texel, about: colors change over hundreds of meters. */
constexpr double kTexelSize = 16.0;
/** Cells beyond the load radius that may still be loaded, on either side. */
constexpr double kSpareCells = 4.0;

uint32_t cellsAcross(double radius, double cellSize) {
	const double needed = 2.0 * (std::ceil(radius * 1.25 / cellSize) + kSpareCells);
	uint32_t cells = 1;
	while (cells < needed) cells *= 2;
	return cells;
}

void store(const Vector3& color, std::vector<uint8_t>& texels) {
	for (int i = 0; i < 3; i++) {
		texels.push_back(
				static_cast<uint8_t>(std::clamp(color[i], 0.0f, 1.0f) * 255.0f + 0.5f));
	}
	texels.push_back(255);
}

}  // namespace

GroundColorMap::GroundColorMap(
		const TerrainGenerator& generator, const WorldGrid& grid, float radius)
	: m_generator(generator),
	  m_grid(grid),
	  m_cellTexels(static_cast<uint32_t>(
			  std::clamp(std::round(grid.cellSize / kTexelSize), 1.0, 64.0))),
	  m_cells(cellsAcross(radius, grid.cellSize)) {}

GroundColorMap::Cell GroundColorMap::cell(const CellCoord& coord) const {
	const WorldVector3 corner = m_grid.cellOrigin(coord);
	const double step = m_grid.cellSize / m_cellTexels;
	Cell colors;
	for (std::vector<uint8_t>& layer : colors) {
		layer.reserve(static_cast<size_t>(m_cellTexels) * m_cellTexels * 4);
	}
	for (uint32_t z = 0; z < m_cellTexels; z++) {
		for (uint32_t x = 0; x < m_cellTexels; x++) {
			const GroundColors here = m_generator.groundColorsAt(
					{corner.x + (x + 0.5) * step, corner.z + (z + 0.5) * step});
			store(here.grass, colors[0]);
			store(here.soil, colors[1]);
		}
	}
	return colors;
}

void GroundColorMap::write(const CellCoord& coord, const Cell& colors) {
	// A power of two, so this is right for negative cells too.
	const auto place = [this](int32_t cell) {
		return (static_cast<uint32_t>(cell) & (m_cells - 1)) * m_cellTexels;
	};
	for (uint32_t layer = 0; layer < kLayers; layer++) {
		texture(layer)->updateRegion(
				place(coord.x), place(coord.z), m_cellTexels, m_cellTexels, colors[layer].data());
	}
}

const std::shared_ptr<Texture>& GroundColorMap::texture(uint32_t layer) {
	if (!m_textures[0]) create();
	return m_textures.at(layer);
}

void GroundColorMap::create() {
	const size_t bytes = static_cast<size_t>(texels()) * texels() * 4;
	for (std::shared_ptr<Texture>& texture : m_textures) {
		// The texture takes ownership of the pixels.
		auto* pixels = new uint8_t[bytes];
		std::fill_n(pixels, bytes, uint8_t{128});
		texture = TextureBuilder(pixels, texels(), texels(), FORMAT_8RGBA)
						  .filterLinear()
						  .srgb()
						  .build();
	}
}

Vector4 GroundColorMap::placement() const {
	return {1.0 / (m_grid.cellSize * m_cells), m_grid.origin.x, m_grid.origin.z, 0.0};
}

}  // namespace bird
