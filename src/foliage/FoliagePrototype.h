#ifndef BIRD_FOLIAGE_PROTOTYPE_H
#define BIRD_FOLIAGE_PROTOTYPE_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../renders/generic/Bounds.h"
#include "../util/Constants.h"
#include "../util/Memory.hpp"
#include "FoliageTypes.h"

namespace bird {

class CollisionShape;
class Mesh;
class Material;
struct ImpostorAtlas;

/** How a prototype is drawn beyond its last mesh level of detail. */
enum class FoliageImpostorMode : uint8_t {
	/** No impostor: instances disappear past the last level's range. */
	None = 0,
	/** A quad turned about its vertical axis, 16 azimuth frames blended. */
	Billboard = 1,
	/** A camera-facing quad, 8 x 8 hemi-octahedral frames blended three at a time. */
	Octahedral = 2
};

/** What a prototype contributes to physics. */
enum class FoliageCollisionKind : uint8_t {
	/** Nothing: grass, flowers, ground cover. */
	None = 0,
	/** A solid upright capsule per instance (trunks, posts). */
	Capsule = 1,
	/** A sensor capsule per instance: overlaps are reported, nothing is blocked (bushes). */
	Sensor = 2,
	/** The triangles of level 0 as drawn, solid (rocks, fallen logs). */
	Mesh = 3
};

/**
 * Shared description of one kind of plant: its levels of detail and their
 * switch points, material, impostor, wind response, density falloff,
 * shadow policy and collision. One prototype serves every instance a
 * FoliageSystem places for it.
 *
 * Levels of detail switch by projected screen size (the fraction of the
 * screen height the plant's bounding sphere covers), so a zoomed camera
 * keeps detail. Level i is drawn while the plant covers at least
 * getLodScreenSize(i); below the last level's size the impostor takes over,
 * or the plant fades out when there is none.
 */
class FoliagePrototype {
   public:
	/**
	 * Loads level 0 from a model file through the ResourceManager.
	 * @throws std::invalid_argument when the path is empty.
	 * @throws std::runtime_error when the model has no meshes.
	 */
	explicit FoliagePrototype(const std::string& lod0Path);
	~FoliagePrototype();

	/** Shared-pointer factory: loads level 0 from a model file. */
	static _ref<FoliagePrototype> create(const std::string& lod0Path);

	/**
	 * Builds a prototype from meshes already in memory (not serializable:
	 * a scene save then fails with a clear error).
	 * @throws std::invalid_argument when the list is empty or holds null.
	 */
	static _ref<FoliagePrototype> fromMeshes(std::vector<_ref<Mesh>> lod0Meshes);

	/** Display name (defaults to the level 0 path). */
	void setName(const std::string& name);
	const std::string& getName() const {
		return m_name;
	}

	// ------------------------------------------------- levels of detail

	/**
	 * Appends a level loaded from a model file.
	 * @param screenSize Projected size below which this level hands over to
	 *        the next (or to the impostor); must be below the previous level's.
	 * @return The new level's index.
	 * @throws std::invalid_argument for an empty path, an out-of-order size,
	 *         or more than FOLIAGE_MAX_LODS levels.
	 */
	uint32_t addLod(const std::string& path, float screenSize);

	/** As addLod(), with meshes already in memory. */
	uint32_t addLodMeshes(std::vector<_ref<Mesh>> meshes, float screenSize);

	/**
	 * Generates levels 1 to count-1 from level 0 with meshoptimizer, at
	 * 50%, 25%, 12% ... of its triangles, halving the screen size each time.
	 * Replaces every level above 0.
	 * @throws std::invalid_argument when count is 0 or above FOLIAGE_MAX_LODS.
	 * @return The number of levels afterwards.
	 */
	uint32_t generateLods(uint32_t count);

	uint32_t getLodCount() const {
		return static_cast<uint32_t>(m_lods.size());
	}

	/** @throws std::out_of_range for a bad level. */
	void setLodScreenSize(uint32_t lod, float screenSize);
	/** @throws std::out_of_range for a bad level. */
	float getLodScreenSize(uint32_t lod) const;
	/** Model path of a level ("" when generated or built in memory). */
	const std::string& getLodPath(uint32_t lod) const;
	/** Triangles of a level, summed over its sub-meshes. */
	uint32_t getLodTriangleCount(uint32_t lod) const;

	/** @throws std::out_of_range for a bad level. */
	BIRD_NO_EXPORT const std::vector<_ref<Mesh>>& getLodMeshes(uint32_t lod) const;

	// ------------------------------------------------------- materials

	/**
	 * Overrides the material of every sub-mesh of every level. Use a
	 * FoliageMaterial to supply a vertex hook; a plain Material is drawn
	 * with the prototype's vertex shader and the engine's foliage surface.
	 */
	void setMaterial(_ref<Material> material);
	_ref<Material> getMaterial() const {
		return m_material;
	}

	/**
	 * Vertex hook used for sub-meshes whose material is not a FoliageMaterial
	 * (for example, the model's own materials). Defaults to
	 * FoliageMaterial::kStaticVertexShader.
	 * @throws std::invalid_argument when the path is empty.
	 */
	void setVertexShader(const std::string& path);
	const std::string& getVertexShader() const {
		return m_vertexShader;
	}

	/** The material a sub-mesh draws with: the override, else the mesh's own. */
	BIRD_NO_EXPORT Material* materialFor(uint32_t lod, uint32_t subMesh) const;

	// ------------------------------------------------- density falloff

	/**
	 * Thins instances smoothly between two camera distances down to a floor
	 * fraction; surviving instances widen to keep ground coverage.
	 * @param startDistance Distance where thinning begins (meters).
	 * @param endDistance Distance where the floor is reached (> start).
	 * @param floor Fraction kept beyond endDistance, in (0, 1]; 1 disables falloff.
	 * @throws std::invalid_argument for out-of-range values.
	 */
	void setDensityFalloff(float startDistance, float endDistance, float floor);
	float getDensityStart() const {
		return m_densityStart;
	}
	float getDensityEnd() const {
		return m_densityEnd;
	}
	float getDensityFloor() const {
		return m_densityFloor;
	}

	/** Rank width over which a thinned instance shrinks away (default 0.08). */
	void setDensityFadeWidth(float width);
	float getDensityFadeWidth() const {
		return m_densityFadeWidth;
	}

	/** Meters over which neighboring levels cross-fade (default 4). */
	void setCrossfadeWidth(float meters);
	float getCrossfadeWidth() const {
		return m_crossfadeWidth;
	}

	/** Distance beyond which nothing is drawn (default 1000). */
	void setMaxDrawDistance(float meters);
	float getMaxDrawDistance() const {
		return m_maxDrawDistance;
	}

	// ------------------------------------------------------- impostor

	void setImpostorMode(FoliageImpostorMode mode);
	FoliageImpostorMode getImpostorMode() const {
		return m_impostorMode;
	}

	/** Pixels per impostor frame (power of two, 32 to 512; default 128). */
	void setImpostorFrameSize(uint32_t pixels);
	uint32_t getImpostorFrameSize() const {
		return m_impostorFrameSize;
	}

	/** The baked impostor, once the renderer has baked or loaded it. */
	BIRD_NO_EXPORT const std::shared_ptr<ImpostorAtlas>& _impostorAtlas() const {
		return m_impostorAtlas;
	}
	BIRD_NO_EXPORT void _setImpostorAtlas(std::shared_ptr<ImpostorAtlas> atlas);

	// ------------------------------------------------------- shadows

	/** Whether instances cast shadows (default true). */
	void setCastShadows(bool castShadows);
	bool getCastShadows() const {
		return m_castShadows;
	}
	/** Camera distance beyond which instances cast no shadow (default 80). */
	void setShadowDistance(float meters);
	float getShadowDistance() const {
		return m_shadowDistance;
	}
	/** Levels added to the camera's level for shadow views (default 1). */
	void setShadowLodBias(uint32_t bias);
	uint32_t getShadowLodBias() const {
		return m_shadowLodBias;
	}

	// --------------------------------------------- wind and appearance

	/** Largest horizontal sway in meters; also expands culling bounds (default 0.3). */
	void setSwayAmplitude(float meters);
	float getSwayAmplitude() const {
		return m_swayAmplitude;
	}
	/** Back-lighting through leaves in [0, 1] (default 0). */
	void setTranslucency(float amount);
	float getTranslucency() const {
		return m_translucency;
	}
	/** How strongly FoliageInteractors bend this plant (default 1; 0 disables). */
	void setInteractionStrength(float strength);
	float getInteractionStrength() const {
		return m_interactionStrength;
	}

	// ------------------------------------------------------- collision

	/**
	 * Sets per-instance collision.
	 * @param kind None, a solid capsule, a sensor capsule, or level 0's triangles.
	 * @param radius Capsule radius at scale 1 (meters, > 0); ignored without a capsule.
	 * @param height Capsule height at scale 1 including caps (>= 2 * radius); likewise.
	 * @throws std::invalid_argument for inconsistent dimensions, or for Mesh
	 *         when level 0 has no CPU-side triangles.
	 */
	void setCollision(FoliageCollisionKind kind, float radius, float height);
	FoliageCollisionKind getCollisionKind() const {
		return m_collisionKind;
	}
	float getCollisionRadius() const {
		return m_collisionRadius;
	}
	float getCollisionHeight() const {
		return m_collisionHeight;
	}
	/** Whether instances collide as a capsule, solid or sensor. */
	bool hasCollisionCapsule() const {
		return m_collisionKind == FoliageCollisionKind::Capsule ||
			   m_collisionKind == FoliageCollisionKind::Sensor;
	}
	/** Level 0's triangles at scale 1, which every instance shares; null unless Mesh. */
	BIRD_NO_EXPORT const std::shared_ptr<const CollisionShape>& getCollisionMesh() const {
		return m_collisionMesh;
	}

	// ------------------------------------------------------- layout

	/**
	 * Edge of the chunks this prototype's instances group into (meters,
	 * > 0). Defaults to 16 for plants under 4 m and 64 otherwise. Takes
	 * effect when the prototype is added to a FoliageSystem.
	 */
	void setChunkSize(float meters);
	float getChunkSize() const {
		return m_chunkSize;
	}

	/** Union of level 0's sub-mesh bounds, at scale 1. */
	const AABB& getLocalBounds() const {
		return m_localBounds;
	}
	/** Bounding-sphere radius of level 0 about its bounds center. */
	float getBoundingRadius() const;
	/** Height of level 0 above its origin (max y), at least 0.01. */
	float getHeight() const;

	/** Bumped by every change the renderer must react to. */
	uint64_t getRevision() const {
		return m_revision;
	}

   private:
	FoliagePrototype() = default;
	struct Lod {
		std::vector<_ref<Mesh>> meshes;
		float screenSize = 0.0f;
		std::string path;
	};
	void appendLod(std::vector<_ref<Mesh>> meshes, float screenSize, std::string path);
	void recomputeBounds();
	void touch() {
		m_revision++;
	}

	std::string m_name;
	std::vector<Lod> m_lods;
	_ref<Material> m_material;
	std::string m_vertexShader;
	float m_densityStart = 30.0f;
	float m_densityEnd = 90.0f;
	float m_densityFloor = 1.0f;
	float m_densityFadeWidth = 0.08f;
	float m_crossfadeWidth = 4.0f;
	float m_maxDrawDistance = 1000.0f;
	FoliageImpostorMode m_impostorMode = FoliageImpostorMode::None;
	uint32_t m_impostorFrameSize = 128;
	std::shared_ptr<ImpostorAtlas> m_impostorAtlas;
	bool m_castShadows = true;
	float m_shadowDistance = 80.0f;
	uint32_t m_shadowLodBias = 1;
	float m_swayAmplitude = 0.3f;
	float m_translucency = 0.0f;
	float m_interactionStrength = 1.0f;
	FoliageCollisionKind m_collisionKind = FoliageCollisionKind::None;
	float m_collisionRadius = 0.0f;
	float m_collisionHeight = 0.0f;
	std::shared_ptr<const CollisionShape> m_collisionMesh;
	float m_chunkSize = 16.0f;
	bool m_chunkSizeExplicit = false;
	AABB m_localBounds;
	uint64_t m_revision = 1;
};

}  // namespace bird

#endif	// BIRD_FOLIAGE_PROTOTYPE_H
