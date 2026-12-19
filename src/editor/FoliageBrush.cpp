#include "FoliageBrush.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "../foliage/FoliageSystem.h"
#include "../renders/DebugDraw.h"
#include "../scene/Scene.h"
#include "../terrain/TerrainComponent.h"

namespace bird {

namespace {

constexpr float kTwoPi = 6.28318530718f;
const Vector4 kPaintColor(0.35f, 0.95f, 0.45f, 1.0f);
const Vector4 kEraseColor(0.95f, 0.35f, 0.3f, 1.0f);

}  // namespace

FoliageBrush::FoliageBrush() = default;

float FoliageBrush::nextUnit() {
	// xorshift32: fast, deterministic, adequate for scatter.
	m_state ^= m_state << 13;
	m_state ^= m_state >> 17;
	m_state ^= m_state << 5;
	return static_cast<float>(m_state >> 8) * (1.0f / 16777216.0f);
}

uint32_t FoliageBrush::paint(FoliageSystem& foliage, const TerrainComponent& terrain,
		const Vector3& center, float deltaSeconds) {
	const FoliageBrushSettings& s = m_settings;
	const float radius = std::max(s.radius, 0.01f);
	const float area = 3.14159265f * radius * radius;
	const uint32_t existing =
			foliage.countInstancesInRadius(center, radius, static_cast<int32_t>(s.prototypeId));
	const float target = s.density * area;
	const float missing = std::max(target - static_cast<float>(existing), 0.0f);
	m_carry += missing * std::clamp(s.flow, 0.0f, 1.0f) * std::max(deltaSeconds, 0.0f) * 4.0f;
	const uint32_t toAdd = static_cast<uint32_t>(std::min(m_carry, missing));
	m_carry -= static_cast<float>(toAdd);
	if (toAdd == 0) return 0;

	std::vector<float> packed;
	packed.reserve(static_cast<size_t>(toAdd) * FOLIAGE_INSTANCE_FLOATS);
	for (uint32_t i = 0; i < toAdd; i++) {
		// Uniform over the disc.
		const float r = radius * std::sqrt(nextUnit());
		const float angle = kTwoPi * nextUnit();
		const float x = center.x + r * std::cos(angle);
		const float z = center.z + r * std::sin(angle);
		const float scale = s.minScale + (s.maxScale - s.minScale) * nextUnit();
		packed.insert(packed.end(), {x, terrain.getHeightAt(x, z), z, kTwoPi * nextUnit(), scale,
											nextUnit(), 0.0f, 0.0f});
	}
	foliage.addInstances(s.prototypeId, packed);
	return toAdd;
}

uint32_t FoliageBrush::erase(FoliageSystem& foliage, const Vector3& center) {
	// A vertical cylinder: slopes inside the brush lose their plants too.
	return foliage.removeInstancesInRadius(
			center, m_settings.radius, static_cast<int32_t>(m_settings.prototypeId));
}

void FoliageBrush::drawOutline(DebugDrawList& draw, const TerrainComponent& terrain,
		const Vector3& center, bool erasing) const {
	constexpr int kSegments = 32;
	const Vector4& color = erasing ? kEraseColor : kPaintColor;
	Vector3 previous;
	for (int i = 0; i <= kSegments; i++) {
		const float angle = kTwoPi * static_cast<float>(i) / kSegments;
		const float x = center.x + m_settings.radius * std::cos(angle);
		const float z = center.z + m_settings.radius * std::sin(angle);
		const Vector3 point(x, terrain.getHeightAt(x, z) + 0.05f, z);
		if (i > 0) draw.line(previous, point, color);
		previous = point;
	}
}

TerrainComponent* FoliageBrush::findTerrain(Scene* root) {
	if (root == nullptr) return nullptr;
	for (auto& component : root->getComponents()) {
		if (auto* terrain = dynamic_cast<TerrainComponent*>(component.get())) return terrain;
	}
	for (auto& child : root->getChildren()) {
		for (auto& component : child->getComponents()) {
			if (auto* terrain = dynamic_cast<TerrainComponent*>(component.get())) return terrain;
		}
		if (auto* sub = dynamic_cast<Scene*>(child.get())) {
			if (TerrainComponent* terrain = findTerrain(sub)) return terrain;
		}
	}
	return nullptr;
}

}  // namespace bird
