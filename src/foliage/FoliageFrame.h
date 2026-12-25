#ifndef BIRD_FOLIAGE_FRAME_H
#define BIRD_FOLIAGE_FRAME_H

#include <memory>
#include <string>
#include <vector>

#include "../renders/generic/GpuLayouts.h"
#include "FoliageCulling.h"

namespace bird {

class FoliageSystem;
class Material;
class Mesh;
class WorldEnvironment;

/** Camera state foliage needs for one frame. */
struct BIRD_NO_EXPORT FoliageFrameInfo {
	Matrix4 viewProjection{1.0f};
	/** Relative to renderOrigin, like every coordinate here. */
	Vector3 cameraPosition{0.0f};
	WorldVector3 renderOrigin{0.0};
	/** 1 / tan(vertical field of view / 2). */
	float projectionScale = 1.0f;
	Frustum frustum;
	float deltaSeconds = 0.0f;
	uint32_t targetWidth = 1;
	uint32_t targetHeight = 1;
};

/** What every renderer computes to draw foliage, whatever the graphics API. */
namespace foliage {

/** The view a frame's camera culls foliage with. */
BIRD_NO_EXPORT FoliageView cameraView(const FoliageFrameInfo& frame);
/** The view a shadow of a frame culls foliage with. */
BIRD_NO_EXPORT FoliageView shadowView(const FoliageFrameInfo& frame, const Frustum& frustum);

/**
 * The square around the camera in which plants stay bent after something
 * walked over them. It moves by whole texels, so that its map can be copied.
 */
class BIRD_NO_EXPORT TrampleRegion {
   public:
	/** Texels along each side of the map. */
	static constexpr uint32_t kResolution = 256;

	/**
	 * Follows the camera for one frame. The first system that enables
	 * trampling decides the region's size.
	 * @return True when the map must be updated with updateConstants().
	 */
	bool advance(const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame);
	/** Push constants of foliage_trample.frag for this frame. */
	const TramplePushConstants& updateConstants() const {
		return m_update;
	}
	bool isActive() const {
		return m_active;
	}
	/** WindUBOData::trampleRegion. */
	Vector4 region() const {
		return Vector4(m_min.x, m_min.y, m_extent, m_active ? 1.0f : 0.0f);
	}

   private:
	bool m_active = false;
	/** The map holds last frame's bends. */
	bool m_valid = false;
	Vector2 m_min{0.0f};
	/** Render origin m_min is relative to. */
	WorldVector3 m_origin{0.0};
	float m_extent = 64.0f;
	TramplePushConstants m_update{};
};

/** Packs wind and the interactors nearest the camera. O(n log n). */
BIRD_NO_EXPORT WindUBOData buildWindBlock(const WorldEnvironment& environment,
		const FoliageFrameInfo& frame, const TrampleRegion& trample);

/**
 * Push constants of a run of draws that share prototype, level and band. An
 * impostor run needs the prototype's atlas.
 */
BIRD_NO_EXPORT FoliagePushConstants pushConstants(const FoliagePrototype& prototype,
		const FoliageDraw& draw, const Matrix4& viewProjection, const Vector3& cameraPosition);

/** What foliage_cull.comp needs of a run; see its Run block. */
struct BIRD_NO_EXPORT CullBounds {
	/** Band near and far, crossfade width, extra radius for sway and bending. */
	Vector4 lodBand{0.0f};
	/** Falloff start, end, floor, fade width. */
	Vector4 density{0.0f, 0.0f, 1.0f, 0.0f};
	/** Bounding sphere in object space: center and radius. */
	Vector4 sphere{0.0f};
};
BIRD_NO_EXPORT CullBounds cullBounds(const FoliagePrototype& prototype, const FoliageDraw& draw);

/** Sources of the program that draws a mesh of a prototype. */
struct BIRD_NO_EXPORT ShaderPaths {
	std::string vertex;
	std::string fragment;
	bool operator<(const ShaderPaths& other) const {
		return vertex != other.vertex ? vertex < other.vertex : fragment < other.fragment;
	}
};
/** @param shadow For the depth-only draw into a shadow map. */
BIRD_NO_EXPORT ShaderPaths meshShaders(
		const FoliagePrototype& prototype, Material* material, bool shadow);
/** The program of impostors, in every view. */
BIRD_NO_EXPORT ShaderPaths impostorShaders();

/** Square from (-1, -1) to (1, 1) that impostors are drawn on. */
BIRD_NO_EXPORT std::shared_ptr<Mesh> buildImpostorQuad();

/** Number of indices of a mesh. */
BIRD_NO_EXPORT uint32_t indexCount(Mesh& mesh);
/** Index count of each mesh that shows a level, or of the impostor quad. */
BIRD_NO_EXPORT std::vector<uint32_t> drawnIndexCounts(
		const FoliagePrototype& prototype, uint8_t lod);

}  // namespace foliage
}  // namespace bird

#endif	// BIRD_FOLIAGE_FRAME_H
