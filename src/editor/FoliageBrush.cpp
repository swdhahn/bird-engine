#include "FoliageBrush.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "../foliage/FoliageSystem.h"
#include "../renders/DebugDraw.h"
#include "../scene/Scene.h"
#include "../terrain/HeightField.h"
#include "../terrain/TerrainComponent.h"

namespace bird {

namespace {

constexpr float kTwoPi = 6.28318530718f;
const Vector4 kPaintColor(0.35f, 0.95f, 0.45f, 1.0f);
const Vector4 kEraseColor(0.95f, 0.35f, 0.3f, 1.0f);

bool isOver(const TerrainComponent& terrain, double x, double z) {
	const WorldVector3 local = WorldVector3(x, 0.0, z) - terrain.getOrigin();
	const HeightField& field = terrain.getHeightField();
	return local.x >= 0.0 && local.z >= 0.0 && local.x < field.getSizeX() &&
		   local.z < field.getSizeZ();
}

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
		const WorldVector3& center, float deltaSeconds) {
	return paint({{&foliage, &terrain}}, center, deltaSeconds);
}

uint32_t FoliageBrush::paint(
		const std::vector<Target>& targets, const WorldVector3& center, float deltaSeconds) {
	if (targets.empty()) return 0;
	const FoliageBrushSettings& s = m_settings;
	const float radius = std::max(s.radius, 0.01f);
	const float area = 3.14159265f * radius * radius;
	uint32_t existing = 0;
	for (const Target& target : targets) {
		existing += target.foliage->countInstancesInRadius(
				center, radius, static_cast<int32_t>(s.prototypeId));
	}
	const float target = s.density * area;
	const float missing = std::max(target - static_cast<float>(existing), 0.0f);
	m_carry += missing * std::clamp(s.flow, 0.0f, 1.0f) * std::max(deltaSeconds, 0.0f) * 4.0f;
	const uint32_t toAdd = static_cast<uint32_t>(std::min(m_carry, missing));
	m_carry -= static_cast<float>(toAdd);
	if (toAdd == 0) return 0;

	std::vector<std::vector<float>> packed(targets.size());
	for (uint32_t i = 0; i < toAdd; i++) {
		// Uniform over the disc.
		const float r = radius * std::sqrt(nextUnit());
		const float angle = kTwoPi * nextUnit();
		const double x = center.x + r * std::cos(angle);
		const double z = center.z + r * std::sin(angle);
		// With several tiles, each point belongs to the one it lies on.
		size_t tile = 0;
		while (targets.size() > 1 && tile < targets.size() &&
				!isOver(*targets[tile].terrain, x, z)) {
			tile++;
		}
		if (tile == targets.size()) continue;
		const Target& ground = targets[tile];
		const Vector3 local(WorldVector3(x, ground.terrain->getHeightAt(x, z), z) -
							ground.foliage->getOrigin());
		const float scale = s.minScale + (s.maxScale - s.minScale) * nextUnit();
		packed[tile].insert(packed[tile].end(),
				{local.x, local.y, local.z, kTwoPi * nextUnit(), scale, nextUnit(), 0.0f, 0.0f});
	}
	uint32_t added = 0;
	for (size_t tile = 0; tile < targets.size(); tile++) {
		if (packed[tile].empty()) continue;
		targets[tile].foliage->addInstances(s.prototypeId, packed[tile]);
		added += static_cast<uint32_t>(packed[tile].size() / FOLIAGE_INSTANCE_FLOATS);
	}
	return added;
}

uint32_t FoliageBrush::erase(FoliageSystem& foliage, const WorldVector3& center) {
	// A vertical cylinder: slopes inside the brush lose their plants too.
	return foliage.removeInstancesInRadius(
			center, m_settings.radius, static_cast<int32_t>(m_settings.prototypeId));
}

void FoliageBrush::drawOutline(DebugDrawList& draw, const TerrainComponent& terrain,
		const WorldVector3& center, bool erasing) const {
	constexpr int kSegments = 32;
	const Vector4& color = erasing ? kEraseColor : kPaintColor;
	WorldVector3 previous;
	for (int i = 0; i <= kSegments; i++) {
		const float angle = kTwoPi * static_cast<float>(i) / kSegments;
		const double x = center.x + m_settings.radius * std::cos(angle);
		const double z = center.z + m_settings.radius * std::sin(angle);
		const WorldVector3 point(x, terrain.getHeightAt(x, z) + 0.05, z);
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
