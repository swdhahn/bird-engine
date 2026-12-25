#include "FoliageFrame.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../renders/generic/Material.h"
#include "../renders/generic/Mesh.h"
#include "../renders/generic/PrimitiveMeshes.h"
#include "../scene/Camera.h"
#include "FoliageInteractor.h"
#include "FoliageMaterial.h"
#include "FoliagePrototype.h"
#include "FoliageSystem.h"
#include "ImpostorAtlas.h"

namespace bird::foliage {

namespace {

float canopyRadius(const FoliagePrototype& prototype) {
	const AABB& bounds = prototype.getLocalBounds();
	if (bounds.isEmpty()) return 1.0f;
	return std::max(std::max(std::abs(bounds.min.x), std::abs(bounds.max.x)),
			std::max(std::abs(bounds.min.z), std::abs(bounds.max.z)));
}

Vector4 densityFalloff(const FoliagePrototype& prototype) {
	return Vector4(prototype.getDensityStart(), prototype.getDensityEnd(),
			prototype.getDensityFloor(), prototype.getDensityFadeWidth());
}

}  // namespace

FoliageView cameraView(const FoliageFrameInfo& frame) {
	FoliageView view;
	view.origin = frame.renderOrigin;
	view.frustum = frame.frustum;
	view.cameraPosition = frame.cameraPosition;
	view.projectionScale = frame.projectionScale;
	return view;
}

FoliageView shadowView(const FoliageFrameInfo& frame, const Frustum& frustum) {
	FoliageView view = cameraView(frame);
	view.frustum = frustum;
	view.shadow = true;
	return view;
}

bool TrampleRegion::advance(
		const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame) {
	const auto trampler = std::find_if(systems.begin(), systems.end(),
			[](const FoliageSystem* system) { return system->isTrampleEnabled(); });
	m_active = trampler != systems.end();
	// Last frame's region, in this frame's coordinates.
	const Vector3 moved(m_origin - frame.renderOrigin);
	const Vector2 previousMin = m_min + Vector2(moved.x, moved.z);
	m_origin = frame.renderOrigin;
	if (!m_active) {
		m_valid = false;
		return false;
	}
	const float extent = (*trampler)->getTrampleExtent();
	if (extent != m_extent) m_valid = false;
	m_extent = extent;
	const float texel = extent / static_cast<float>(kResolution);
	m_min = Vector2(std::floor((frame.cameraPosition.x - 0.5f * extent) / texel) * texel,
			std::floor((frame.cameraPosition.z - 0.5f * extent) / texel) * texel);
	m_update.region = Vector4(m_min.x, m_min.y, extent,
			std::exp(-std::max(frame.deltaSeconds, 0.0f) / (*trampler)->getTrampleRecoveryTime()));
	const Vector2 shift =
			m_valid ? (m_min - previousMin) / extent : Vector2(4.0f);  // outside: start empty
	m_update.shift = Vector4(shift, 0.0f, 0.0f);
	m_valid = true;
	return true;
}

WindUBOData buildWindBlock(const WorldEnvironment& environment, const FoliageFrameInfo& frame,
		const TrampleRegion& trample) {
	WindUBOData wind{};
	Vector3 direction(environment.windDirection.x, 0.0f, environment.windDirection.z);
	direction =
			glm::length(direction) > 1e-5f ? glm::normalize(direction) : Vector3(1.0f, 0.0f, 0.0f);
	wind.direction = Vector4(direction, std::clamp(environment.windStrength, 0.0f, 4.0f));
	wind.gust = Vector4(std::max(environment.windGustStrength, 0.0f),
			std::max(environment.windGustScale, 1.0f), environment.windGustSpeed,
			std::clamp(environment.windTurbulence, 0.0f, 1.0f));
	wind.trampleRegion = trample.region();

	std::vector<std::pair<float, FoliageInteractor*>> nearest;
	for (FoliageInteractor* interactor : FoliageInteractor::all()) {
		const Vector3 center(interactor->getWorldCenter() - frame.renderOrigin);
		nearest.emplace_back(glm::length(center - frame.cameraPosition), interactor);
	}
	std::sort(nearest.begin(), nearest.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });
	const uint32_t count =
			static_cast<uint32_t>(std::min<size_t>(nearest.size(), WIND_MAX_INTERACTORS));
	for (uint32_t i = 0; i < count; i++) {
		FoliageInteractor& interactor = *nearest[i].second;
		wind.interactors[i] = Vector4(
				Vector3(interactor.getWorldCenter() - frame.renderOrigin), interactor.getRadius());
		wind.interactorStrength[i / 4][i % 4] = interactor.getStrength();
	}
	wind.interactorInfo = Vector4(static_cast<float>(count), 0.0f, 0.0f, 0.0f);
	return wind;
}

FoliagePushConstants pushConstants(const FoliagePrototype& prototype, const FoliageDraw& draw,
		const Matrix4& viewProjection, const Vector3& cameraPosition) {
	FoliagePushConstants push{};
	push.viewProjection = viewProjection;
	push.cameraPosition = Vector4(cameraPosition, 0.0f);
	push.lodBand = Vector4(draw.bandNear, draw.bandFar, prototype.getCrossfadeWidth(),
			prototype.getTranslucency());
	push.density = densityFalloff(prototype);
	if (draw.lod != FOLIAGE_IMPOSTOR_LOD) {
		push.prototypeParams = Vector4(prototype.getHeight(), prototype.getSwayAmplitude(),
				canopyRadius(prototype), prototype.getInteractionStrength());
		return push;
	}
	const ImpostorAtlas& atlas = *prototype._impostorAtlas();
	const float frames = static_cast<float>(atlas.framesPerSide);
	push.prototypeParams = Vector4(
			atlas.mode == FoliageImpostorMode::Octahedral ? -frames : frames, atlas.center);
	push.cameraPosition.w = atlas.radius;
	return push;
}

CullBounds cullBounds(const FoliagePrototype& prototype, const FoliageDraw& draw) {
	// Interactors and trampling bend a plant by less than half its height.
	const float bend = 0.5f * prototype.getHeight() *
					   std::clamp(prototype.getInteractionStrength(), 0.0f, 1.0f);
	CullBounds bounds;
	bounds.lodBand = Vector4(draw.bandNear, draw.bandFar, prototype.getCrossfadeWidth(),
			prototype.getSwayAmplitude() + bend);
	bounds.density = densityFalloff(prototype);
	bounds.sphere = Vector4(prototype.getLocalBounds().center(), prototype.getBoundingRadius());
	const auto& atlas = prototype._impostorAtlas();
	if (draw.lod == FOLIAGE_IMPOSTOR_LOD && atlas) {
		bounds.sphere = Vector4(atlas->center, 1.4143f * atlas->radius);  // a quad's corner
	}
	return bounds;
}

ShaderPaths meshShaders(const FoliagePrototype& prototype, Material* material, bool shadow) {
	ShaderPaths paths{prototype.getVertexShader(), FoliageMaterial::kDefaultFragmentShader};
	if (const auto* custom = dynamic_cast<const FoliageMaterial*>(material)) {
		paths = {custom->getVertexShaderPath(), custom->getFragmentShaderPath()};
	}
	if (shadow) paths.fragment = "assets/shaders/foliage_shadow.frag";
	return paths;
}

ShaderPaths impostorShaders() {
	return {"assets/shaders/foliage_impostor.vert", "assets/shaders/foliage_impostor.frag"};
}

std::shared_ptr<Mesh> buildImpostorQuad() {
	PrimitiveGeometry quad;
	quad.positions = {-1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f, 0.0f};
	quad.indices = {0, 1, 2, 0, 2, 3};
	return buildPositionMesh(quad);
}

uint32_t indexCount(Mesh& mesh) {
	const auto* indices = mesh.getIndexBuffer();
	return indices ? static_cast<uint32_t>(indices->getBufferSize()) : 0u;
}

std::vector<uint32_t> drawnIndexCounts(const FoliagePrototype& prototype, uint8_t lod) {
	if (lod == FOLIAGE_IMPOSTOR_LOD) return {6};
	std::vector<uint32_t> counts;
	for (const auto& mesh : prototype.getLodMeshes(lod)) counts.push_back(indexCount(*mesh));
	return counts;
}

}  // namespace bird::foliage
