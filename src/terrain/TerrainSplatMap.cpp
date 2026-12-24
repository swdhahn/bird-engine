#include "TerrainSplatMap.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "HeightField.h"

namespace bird {

namespace {

constexpr float kRadiansToDegrees = 57.29577951308232f;

/** 1 inside [lo, hi], fading linearly to 0 over `blend` outside it. */
float rangeWeight(float value, float lo, float hi, float blend) {
	if (value >= lo && value <= hi) return 1.0f;
	if (blend <= 0.0f) return 0.0f;
	const float outside = value < lo ? lo - value : value - hi;
	return std::max(0.0f, 1.0f - outside / blend);
}

Vector4 normalizeWeights(const Vector4& weights, uint32_t fallbackLayer) {
	const Vector4 clamped = glm::max(weights, Vector4(0.0f));
	const float sum = clamped.x + clamped.y + clamped.z + clamped.w;
	if (sum <= 1e-6f) {
		Vector4 oneHot(0.0f);
		oneHot[static_cast<int>(fallbackLayer)] = 1.0f;
		return oneHot;
	}
	return clamped / sum;
}

}  // namespace

TerrainSplatMap::TerrainSplatMap(uint32_t width, uint32_t height)
	: m_width(width), m_height(height) {
	constexpr uint32_t kMaxSide = 8192;
	if (width == 0 || height == 0 || width > kMaxSide || height > kMaxSide) {
		throw std::invalid_argument("TerrainSplatMap: dimensions must be in [1, 8192]");
	}
	m_pixels.resize(static_cast<size_t>(width) * height * 4);
	for (uint32_t layer = 1; layer < kLayerCount; layer++) m_rules[layer].strength = 0.0f;
	fill(0);
}

void TerrainSplatMap::setRule(uint32_t layer, const TerrainSplatRule& rule) {
	m_rules[requireLayer(layer)] = rule;
}

const TerrainSplatRule& TerrainSplatMap::getRule(uint32_t layer) const {
	return m_rules[requireLayer(layer)];
}

uint32_t TerrainSplatMap::requireLayer(uint32_t layer) {
	if (layer >= kLayerCount) {
		throw std::out_of_range("TerrainSplatMap: layer " + std::to_string(layer) +
								" exceeds the 4 available layers");
	}
	return layer;
}

void TerrainSplatMap::store(size_t texel, const Vector4& weights) {
	quantize(weights, &m_pixels[texel * 4]);
}

void TerrainSplatMap::quantize(const Vector4& weights, uint8_t* p) {
	// Quantize, then give the rounding residue to the strongest channel so
	// the four bytes always sum to exactly 255.
	int sum = 0, strongest = 0;
	for (int c = 0; c < 4; c++) {
		p[c] = static_cast<uint8_t>(std::lround(std::clamp(weights[c], 0.0f, 1.0f) * 255.0f));
		sum += p[c];
		if (weights[c] > weights[strongest]) strongest = c;
	}
	p[strongest] = static_cast<uint8_t>(std::clamp(p[strongest] + (255 - sum), 0, 255));
}

void TerrainSplatMap::markDirty(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
	if (!m_dirty) {
		m_dirtyX0 = x0;
		m_dirtyY0 = y0;
		m_dirtyX1 = x1;
		m_dirtyY1 = y1;
		m_dirty = true;
	} else {
		m_dirtyX0 = std::min(m_dirtyX0, x0);
		m_dirtyY0 = std::min(m_dirtyY0, y0);
		m_dirtyX1 = std::max(m_dirtyX1, x1);
		m_dirtyY1 = std::max(m_dirtyY1, y1);
	}
}

bool TerrainSplatMap::peekDirty(uint32_t& x0, uint32_t& y0, uint32_t& x1, uint32_t& y1) const {
	if (!m_dirty) return false;
	x0 = m_dirtyX0;
	y0 = m_dirtyY0;
	x1 = m_dirtyX1;
	y1 = m_dirtyY1;
	return true;
}

void TerrainSplatMap::clearDirty() { m_dirty = false; }

void TerrainSplatMap::replacePixels(const std::vector<uint8_t>& pixels) {
	if (pixels.size() != m_pixels.size()) {
		throw std::invalid_argument("TerrainSplatMap::replacePixels: byte count does not match the map");
	}
	m_pixels = pixels;
	markDirty(0, 0, m_width - 1, m_height - 1);
	m_revision++;
}

void TerrainSplatMap::fill(uint32_t layer) {
	Vector4 oneHot(0.0f);
	oneHot[static_cast<int>(requireLayer(layer))] = 1.0f;
	const size_t texels = static_cast<size_t>(m_width) * m_height;
	for (size_t i = 0; i < texels; i++) store(i, oneHot);
	markDirty(0, 0, m_width - 1, m_height - 1);
	m_revision++;
}

void TerrainSplatMap::paint(const Vector2& uv, float radius, uint32_t layer, float strength) {
	paint(uv, Vector2(radius), layer, strength);
}

void TerrainSplatMap::paint(const Vector2& uv, const Vector2& radiusUv, uint32_t layer,
							float strength) {
	requireLayer(layer);
	if (!(radiusUv.x > 0.0f) || !(radiusUv.y > 0.0f)) {
		throw std::invalid_argument("TerrainSplatMap::paint: radius must be positive");
	}
	strength = std::clamp(strength, 0.0f, 1.0f);
	if (strength == 0.0f) return;
	Vector4 target(0.0f);
	target[static_cast<int>(layer)] = 1.0f;

	// Only the texels inside the brush's bounding box are visited.
	const float cx = uv.x * m_width, cy = uv.y * m_height;
	const float rx = radiusUv.x * m_width, ry = radiusUv.y * m_height;
	const int32_t x0 = std::max(0, static_cast<int32_t>(std::floor(cx - rx)));
	const int32_t x1 = std::min<int32_t>(m_width - 1, static_cast<int32_t>(std::ceil(cx + rx)));
	const int32_t y0 = std::max(0, static_cast<int32_t>(std::floor(cy - ry)));
	const int32_t y1 = std::min<int32_t>(m_height - 1, static_cast<int32_t>(std::ceil(cy + ry)));
	if (x0 > x1 || y0 > y1) return;
	bool changed = false;
	for (int32_t y = y0; y <= y1; y++) {
		for (int32_t x = x0; x <= x1; x++) {
			const float du = (x + 0.5f) / m_width - uv.x;
			const float dv = (y + 0.5f) / m_height - uv.y;
			const float nx = du / radiusUv.x;
			const float ny = dv / radiusUv.y;
			const float d = std::sqrt(nx * nx + ny * ny);
			if (d >= 1.0f) continue;
			const float falloff = 1.0f - d * d * (3.0f - 2.0f * d);  // smoothstep rim
			const float amount = strength * falloff;
			const size_t texel = static_cast<size_t>(y) * m_width + x;
			// Mixing two normalized vectors keeps the result normalized.
			store(texel, getWeights(x, y) * (1.0f - amount) + target * amount);
			changed = true;
		}
	}
	if (changed) {
		markDirty(static_cast<uint32_t>(x0), static_cast<uint32_t>(y0),
				  static_cast<uint32_t>(x1), static_cast<uint32_t>(y1));
		m_revision++;
	}
}

Vector4 TerrainSplatMap::weightsFromRules(
		const std::array<TerrainSplatRule, kLayerCount>& rules, float height, float slopeDegrees) {
	Vector4 weights(0.0f);
	for (uint32_t layer = 0; layer < kLayerCount; layer++) {
		const TerrainSplatRule& r = rules[layer];
		weights[static_cast<int>(layer)] =
				r.strength * rangeWeight(height, r.minHeight, r.maxHeight, r.blend) *
				rangeWeight(slopeDegrees, r.minSlope, r.maxSlope, r.blend);
	}
	return normalizeWeights(weights, 0);
}

void TerrainSplatMap::generateFromRules(const HeightField& field) {
	for (uint32_t y = 0; y < m_height; y++) {
		for (uint32_t x = 0; x < m_width; x++) {
			const float localX = (x + 0.5f) / m_width * field.getSizeX();
			const float localZ = (y + 0.5f) / m_height * field.getSizeZ();
			const float height = field.getHeightAt(localX, localZ);
			const Vector3 normal = field.getNormalAt(localX, localZ);
			const float slope =
				std::acos(std::clamp(normal.y, -1.0f, 1.0f)) * kRadiansToDegrees;
			store(static_cast<size_t>(y) * m_width + x, weightsFromRules(m_rules, height, slope));
		}
	}
	markDirty(0, 0, m_width - 1, m_height - 1);
	m_revision++;
}

Vector4 TerrainSplatMap::getWeights(uint32_t x, uint32_t y) const {
	x = std::min(x, m_width - 1);
	y = std::min(y, m_height - 1);
	const uint8_t* p = &m_pixels[(static_cast<size_t>(y) * m_width + x) * 4];
	return Vector4(p[0], p[1], p[2], p[3]) / 255.0f;
}

}  // namespace bird
