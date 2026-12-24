#include "HeightField.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

#include "../platform/VFS.h"
#include "../util/ResourceManager.h"
#include "HeightmapFormat.h"

namespace bird {

HeightField::HeightField(uint32_t width, uint32_t depth, float spacing, float height)
	: m_width(width), m_depth(depth), m_spacing(spacing) {
	if (width < 2 || depth < 2) {
		throw std::invalid_argument("HeightField: needs at least 2x2 samples");
	}
	if (!(spacing > 0.0f) || !std::isfinite(spacing)) {
		throw std::invalid_argument("HeightField: spacing must be positive");
	}
	m_heights.assign(static_cast<size_t>(width) * depth, height);
}

_ref<HeightField> HeightField::generate(uint32_t width, uint32_t depth, float spacing,
										const TerrainNoiseSettings& noise) {
	const TerrainNoise generator(noise);
	auto field = std::make_shared<HeightField>(width, depth, spacing);
	for (uint32_t z = 0; z < depth; z++) {
		for (uint32_t x = 0; x < width; x++) {
			field->m_heights[static_cast<size_t>(z) * width + x] =
				generator.sample(x * spacing, z * spacing);
		}
	}
	return field;
}

_ref<HeightField> HeightField::fromNormalized(const std::vector<uint16_t>& samples,
											  uint32_t width, uint32_t depth,
											  float spacing, float heightScale,
											  float baseHeight) {
	if (samples.size() != static_cast<size_t>(width) * depth) {
		throw std::invalid_argument("HeightField::fromNormalized: needs width * depth samples");
	}
	auto field = std::make_shared<HeightField>(width, depth, spacing);
	const float scale = heightScale / 65535.0f;
	for (size_t i = 0; i < samples.size(); i++) {
		field->m_heights[i] = baseHeight + samples[i] * scale;
	}
	return field;
}

_ref<HeightField> HeightField::fromSamples(
		std::vector<float> samples, uint32_t width, uint32_t depth, float spacing) {
	if (samples.size() != static_cast<size_t>(width) * depth) {
		throw std::invalid_argument("HeightField::fromSamples: needs width * depth samples");
	}
	auto field = std::make_shared<HeightField>(width, depth, spacing);
	field->m_heights = std::move(samples);
	return field;
}

_ref<HeightField> HeightField::loadHeightmap(const std::string& path, float spacing,
											 float heightScale, float baseHeight) {
	const std::string bakedPath = ResourceManager::RESOURCE_PATH + path + ".bird";
	const auto bytes = platform::VFS::get().readFile(bakedPath);
	if (!bytes) {
		throw std::runtime_error("HeightField::loadHeightmap: missing bake " + bakedPath +
								 " (run BuildTools on a *.height.png)");
	}
	const format::HeightmapFileData data =
		format::readHeightmap(bytes->data(), bytes->size(), bakedPath);
	return fromNormalized(data.samples, data.width, data.depth, spacing, heightScale,
						  baseHeight);
}

void HeightField::setApron(std::vector<float> samples) {
	if (samples.size() !=
			2 * (static_cast<size_t>(m_width) + 2) + 2 * static_cast<size_t>(m_depth)) {
		throw std::invalid_argument("HeightField::setApron: samples must surround the grid");
	}
	m_apron = std::move(samples);
}

float HeightField::getSample(int32_t x, int32_t z) const {
	if (!m_apron.empty()) {
		const int32_t width = static_cast<int32_t>(m_width);
		const int32_t depth = static_cast<int32_t>(m_depth);
		x = std::clamp(x, -1, width);
		z = std::clamp(z, -1, depth);
		const size_t row = static_cast<size_t>(width) + 2;
		if (z == -1) return m_apron[static_cast<size_t>(x + 1)];
		if (z == depth) return m_apron[row + static_cast<size_t>(x + 1)];
		if (x == -1) return m_apron[2 * row + static_cast<size_t>(z)];
		if (x == width) return m_apron[2 * row + static_cast<size_t>(depth + z)];
	}
	x = std::clamp(x, 0, static_cast<int32_t>(m_width) - 1);
	z = std::clamp(z, 0, static_cast<int32_t>(m_depth) - 1);
	return m_heights[static_cast<size_t>(z) * m_width + x];
}

void HeightField::markDirty(uint32_t x, uint32_t z) {
	if (!m_dirty) {
		m_dirtyX0 = m_dirtyX1 = x;
		m_dirtyZ0 = m_dirtyZ1 = z;
		m_dirty = true;
	} else {
		m_dirtyX0 = std::min(m_dirtyX0, x);
		m_dirtyZ0 = std::min(m_dirtyZ0, z);
		m_dirtyX1 = std::max(m_dirtyX1, x);
		m_dirtyZ1 = std::max(m_dirtyZ1, z);
	}
	m_revision++;
}

void HeightField::setSample(uint32_t x, uint32_t z, float height) {
	if (x >= m_width || z >= m_depth) {
		throw std::out_of_range("HeightField::setSample: (" + std::to_string(x) + ", " +
								std::to_string(z) + ") outside the grid");
	}
	m_heights[static_cast<size_t>(z) * m_width + x] = height;
	markDirty(x, z);
}

bool HeightField::takeDirtyRegion(HeightDirtyRegion& region) {
	if (!m_dirty) return false;
	region.x0 = m_dirtyX0;
	region.z0 = m_dirtyZ0;
	region.x1 = m_dirtyX1;
	region.z1 = m_dirtyZ1;
	m_dirty = false;
	return true;
}

float HeightField::getHeightAt(float x, float z) const {
	const float gx = std::clamp(x / m_spacing, 0.0f, static_cast<float>(m_width - 1));
	const float gz = std::clamp(z / m_spacing, 0.0f, static_cast<float>(m_depth - 1));
	const int32_t x0 = std::min(static_cast<int32_t>(gx), static_cast<int32_t>(m_width) - 2);
	const int32_t z0 = std::min(static_cast<int32_t>(gz), static_cast<int32_t>(m_depth) - 2);
	const float tx = gx - x0, tz = gz - z0;
	const float h00 = getSample(x0, z0), h10 = getSample(x0 + 1, z0);
	const float h01 = getSample(x0, z0 + 1), h11 = getSample(x0 + 1, z0 + 1);
	const float top = h00 + (h10 - h00) * tx;
	const float bottom = h01 + (h11 - h01) * tx;
	return top + (bottom - top) * tz;
}

Vector3 HeightField::getSampleNormal(int32_t x, int32_t z) const {
	const float dx = getSample(x + 1, z) - getSample(x - 1, z);
	const float dz = getSample(x, z + 1) - getSample(x, z - 1);
	if (!m_apron.empty()) {
		return glm::normalize(Vector3(-dx / (2.0f * m_spacing), 1.0f, -dz / (2.0f * m_spacing)));
	}
	// The step between the two samples, which is one spacing at the edges.
	const float stepX = (std::min<int32_t>(x + 1, m_width - 1) - std::max(x - 1, 0)) * m_spacing;
	const float stepZ = (std::min<int32_t>(z + 1, m_depth - 1) - std::max(z - 1, 0)) * m_spacing;
	return glm::normalize(Vector3(-dx / stepX, 1.0f, -dz / stepZ));
}

Vector3 HeightField::getNormalAt(float x, float z) const {
	const float e = m_spacing;
	const float dx = getHeightAt(x + e, z) - getHeightAt(x - e, z);
	const float dz = getHeightAt(x, z + e) - getHeightAt(x, z - e);
	return glm::normalize(Vector3(-dx / (2.0f * e), 1.0f, -dz / (2.0f * e)));
}

namespace {

bool clipSlab(float origin, float direction, float minBound, float maxBound, float& t0,
			  float& t1) {
	if (std::abs(direction) < 1e-8f) return origin >= minBound && origin <= maxBound;
	const float inv = 1.0f / direction;
	float enter = (minBound - origin) * inv;
	float exit = (maxBound - origin) * inv;
	if (enter > exit) std::swap(enter, exit);
	t0 = std::max(t0, enter);
	t1 = std::min(t1, exit);
	return t0 <= t1;
}

/**
 * Möller–Trumbore, both faces. `t` is the distance along a normalized ray.
 * The returned normal follows the given winding.
 */
bool rayTriangle(const Vector3& origin, const Vector3& direction, const Vector3& v0,
				 const Vector3& v1, const Vector3& v2, float& t, Vector3& normal) {
	constexpr float kEpsilon = 1e-7f;
	const Vector3 edge1 = v1 - v0;
	const Vector3 edge2 = v2 - v0;
	const Vector3 p = glm::cross(direction, edge2);
	const float det = glm::dot(edge1, p);
	if (std::abs(det) < kEpsilon) return false;
	const float invDet = 1.0f / det;
	const Vector3 s = origin - v0;
	const float u = invDet * glm::dot(s, p);
	if (u < 0.0f || u > 1.0f) return false;
	const Vector3 q = glm::cross(s, edge1);
	const float v = invDet * glm::dot(direction, q);
	if (v < 0.0f || u + v > 1.0f) return false;
	const float distance = invDet * glm::dot(edge2, q);
	if (distance < 0.0f) return false;
	const Vector3 raw = glm::cross(edge1, edge2);
	const float length2 = glm::dot(raw, raw);
	if (length2 < kEpsilon) return false;
	t = distance;
	normal = raw / std::sqrt(length2);
	return true;
}

}  // namespace

std::optional<HeightFieldHit> HeightField::raycast(const Vector3& origin,
												   const Vector3& direction,
												   float maxDistance) const {
	if (!(maxDistance > 0.0f) || !std::isfinite(maxDistance)) {
		throw std::invalid_argument("HeightField::raycast: maxDistance must be positive");
	}
	const float length = glm::length(direction);
	if (!(length > 0.0f) || !std::isfinite(length)) {
		throw std::invalid_argument("HeightField::raycast: direction must be non-zero");
	}
	const Vector3 dir = direction / length;
	const float sizeX = getSizeX();
	const float sizeZ = getSizeZ();
	float t0 = 0.0f;
	float t1 = maxDistance;
	if (!clipSlab(origin.x, dir.x, 0.0f, sizeX, t0, t1) ||
		!clipSlab(origin.z, dir.z, 0.0f, sizeZ, t0, t1)) {
		return std::nullopt;
	}

	const int cellsX = static_cast<int>(m_width) - 1;
	const int cellsZ = static_cast<int>(m_depth) - 1;
	Vector3 at = origin + dir * t0;
	at.x = std::clamp(at.x, 0.0f, std::nextafter(sizeX, 0.0f));
	at.z = std::clamp(at.z, 0.0f, std::nextafter(sizeZ, 0.0f));
	int ix = std::clamp(static_cast<int>(std::floor(at.x / m_spacing)), 0, cellsX - 1);
	int iz = std::clamp(static_cast<int>(std::floor(at.z / m_spacing)), 0, cellsZ - 1);

	const int stepX = dir.x > 0.0f ? 1 : (dir.x < 0.0f ? -1 : 0);
	const int stepZ = dir.z > 0.0f ? 1 : (dir.z < 0.0f ? -1 : 0);
	const float infinity = std::numeric_limits<float>::infinity();
	const float tDeltaX = stepX == 0 ? infinity : std::abs(m_spacing / dir.x);
	const float tDeltaZ = stepZ == 0 ? infinity : std::abs(m_spacing / dir.z);
	const float boundaryX =
		(stepX > 0 ? (ix + 1) * m_spacing : ix * m_spacing);
	const float boundaryZ =
		(stepZ > 0 ? (iz + 1) * m_spacing : iz * m_spacing);
	float tMaxX = stepX == 0 ? infinity : (boundaryX - at.x) / dir.x;
	float tMaxZ = stepZ == 0 ? infinity : (boundaryZ - at.z) / dir.z;
	if (tMaxX < 0.0f) tMaxX = 0.0f;
	if (tMaxZ < 0.0f) tMaxZ = 0.0f;

	const auto sampleVertex = [&](int x, int z) {
		return Vector3(x * m_spacing, getSample(x, z), z * m_spacing);
	};
	const int cellBudget = cellsX * cellsZ + 1;
	for (int visited = 0; visited < cellBudget; visited++) {
		const Vector3 v00 = sampleVertex(ix, iz);
		const Vector3 v10 = sampleVertex(ix + 1, iz);
		const Vector3 v01 = sampleVertex(ix, iz + 1);
		const Vector3 v11 = sampleVertex(ix + 1, iz + 1);
		float best = maxDistance + 1.0f;
		Vector3 bestNormal(0.0f, 1.0f, 0.0f);
		float distance = 0.0f;
		Vector3 normal(0.0f);
		// Winding matches TerrainMesher: (x, z), (x, z + 1), (x + 1, z).
		if (rayTriangle(origin, dir, v00, v01, v10, distance, normal) && distance <= t1 &&
			distance < best) {
			best = distance;
			bestNormal = normal;
		}
		if (rayTriangle(origin, dir, v10, v01, v11, distance, normal) && distance <= t1 &&
			distance < best) {
			best = distance;
			bestNormal = normal;
		}
		if (best <= t1) {
			HeightFieldHit hit;
			hit.distance = best;
			hit.position = origin + dir * best;
			hit.normal = bestNormal;
			return hit;
		}
		if (stepX == 0 && stepZ == 0) return std::nullopt;
		if (tMaxX < tMaxZ) {
			if (t0 + tMaxX > t1) return std::nullopt;
			ix += stepX;
			if (ix < 0 || ix >= cellsX) return std::nullopt;
			tMaxX += tDeltaX;
		} else {
			if (t0 + tMaxZ > t1) return std::nullopt;
			iz += stepZ;
			if (iz < 0 || iz >= cellsZ) return std::nullopt;
			tMaxZ += tDeltaZ;
		}
	}
	return std::nullopt;
}

float HeightField::getMinHeight() const {
	return *std::min_element(m_heights.begin(), m_heights.end());
}

float HeightField::getMaxHeight() const {
	return *std::max_element(m_heights.begin(), m_heights.end());
}

}  // namespace bird
