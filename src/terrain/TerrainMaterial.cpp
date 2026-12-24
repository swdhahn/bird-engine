#include "TerrainMaterial.h"

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "../renders/generic/Texture.h"

namespace bird {

namespace {

uint32_t requireLayer(uint32_t index) {
	if (index >= TerrainMaterial::kLayerCount) {
		throw std::out_of_range("TerrainMaterial: layer " + std::to_string(index) +
								" exceeds the 4 available layers");
	}
	return index;
}

}  // namespace

TerrainMaterial::TerrainMaterial(uint32_t controlWidth, uint32_t controlHeight)
	: ShaderMaterial(kShaderPath),
	  m_splatMap(controlWidth, controlHeight == 0 ? controlWidth : controlHeight) {
	// Distinct default tints keep an untextured terrain readable.
	const Vector3 defaults[kLayerCount] = {{0.30f, 0.45f, 0.20f},
										   {0.45f, 0.40f, 0.33f},
										   {0.50f, 0.50f, 0.52f},
										   {0.92f, 0.94f, 0.97f}};
	for (uint32_t i = 0; i < kLayerCount; i++) {
		TerrainLayer layer;
		layer.tint = defaults[i];
		setLayer(i, layer);
	}
	applyShading();
}

_ref<TerrainMaterial> TerrainMaterial::create(uint32_t controlWidth, uint32_t controlHeight) {
	return std::make_shared<TerrainMaterial>(controlWidth, controlHeight);
}

TerrainMaterial& TerrainMaterial::setLayer(uint32_t index, const TerrainLayer& layer) {
	m_layers[requireLayer(index)] = layer;
	// Parameter layout documented in assets/shaders/terrain.frag.
	setParameter(index, Vector4(layer.tiling, layer.roughness, layer.metallic,
								layer.albedo ? 1.0f : 0.0f));
	setParameter(kLayerCount + index, Vector4(layer.tint, 0.0f));
	setCustomTexture(1 + index, layer.albedo);
	return *this;
}

TerrainMaterial& TerrainMaterial::setGroundColors(
		const std::array<std::shared_ptr<Texture>, 2>& maps, const Vector4& placement) {
	for (uint32_t i = 0; i < maps.size(); i++) {
		if (m_layers[i].albedo) continue;
		setParameter(kLayerCount + i, Vector4(m_layers[i].tint, 1.0f));
		setCustomTexture(1 + i, maps[i]);
	}
	setParameter(kPlacementParameter, placement);
	return *this;
}

const TerrainLayer& TerrainMaterial::getLayer(uint32_t index) const {
	return m_layers[requireLayer(index)];
}

float TerrainMaterial::requireFinite(float value, const char* what) {
	if (!std::isfinite(value)) {
		throw std::invalid_argument(std::string("TerrainMaterial::") + what +
									": value must be finite");
	}
	return value;
}

void TerrainMaterial::applyShading() {
	setParameter(kShadingParameter, Vector4(m_heightBlend, m_triplanarSlope, m_triplanarWidth,
											m_macroStrength));
}

TerrainMaterial& TerrainMaterial::setHeightBlend(float sharpness) {
	m_heightBlend = requireFinite(sharpness, "setHeightBlend");
	applyShading();
	return *this;
}

TerrainMaterial& TerrainMaterial::setTriplanarSlope(float degrees) {
	m_triplanarSlope = requireFinite(degrees, "setTriplanarSlope");
	applyShading();
	return *this;
}

TerrainMaterial& TerrainMaterial::setTriplanarWidth(float degrees) {
	m_triplanarWidth = requireFinite(degrees, "setTriplanarWidth");
	applyShading();
	return *this;
}

TerrainMaterial& TerrainMaterial::setMacroStrength(float strength) {
	m_macroStrength = requireFinite(strength, "setMacroStrength");
	applyShading();
	return *this;
}

void TerrainMaterial::uploadControlMap() {
	const std::vector<uint8_t>& pixels = m_splatMap.getPixels();
	// Texture takes ownership of a new[] buffer.
	auto* copy = new uint8_t[pixels.size()];
	std::memcpy(copy, pixels.data(), pixels.size());
	m_control = TextureBuilder(copy, m_splatMap.getWidth(), m_splatMap.getHeight(), FORMAT_8RGBA)
					.filterLinear()
					.clampToEdge()
					.build();
	setCustomTexture(0, m_control);
}

void TerrainMaterial::syncControlMap() {
	const uint64_t revision = m_splatMap.getRevision();
	if (m_uploadedRevision == revision) return;
	if (!m_control) {
		uploadControlMap();
		m_splatMap.clearDirty();
		m_uploadedRevision = revision;
		return;
	}
	uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	if (!m_splatMap.peekDirty(x0, y0, x1, y1)) {
		uploadControlMap();
		m_uploadedRevision = revision;
		return;
	}
	const uint32_t width = x1 - x0 + 1;
	const uint32_t height = y1 - y0 + 1;
	const uint32_t mapWidth = m_splatMap.getWidth();
	const std::vector<uint8_t>& pixels = m_splatMap.getPixels();
	std::vector<uint8_t> packed(static_cast<size_t>(width) * height * 4);
	for (uint32_t row = 0; row < height; row++) {
		const size_t source = (static_cast<size_t>(y0 + row) * mapWidth + x0) * 4;
		std::memcpy(packed.data() + static_cast<size_t>(row) * width * 4, pixels.data() + source,
					static_cast<size_t>(width) * 4);
	}
	// Leave the dirty rectangle in place when the upload throws.
	m_control->updateRegion(x0, y0, width, height, packed.data());
	m_splatMap.clearDirty();
	m_uploadedRevision = revision;
}

}  // namespace bird
