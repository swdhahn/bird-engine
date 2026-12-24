#ifndef BIRD_TERRAIN_TERRAINCOMPONENT_H
#define BIRD_TERRAIN_TERRAINCOMPONENT_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../navigation/NavTypes.h"
#include "../physics/CollisionShape.h"
#include "../renders/generic/Buffer.h"
#include "../scene/components/ProcessScript.h"
#include "../util/Constants.h"
#include "HeightField.h"
#include "TerrainLod.h"
#include "TerrainMaterial.h"
#include "TerrainMesher.h"

namespace bird {

class Mesh;
class NavMesh;

/** Layout and behavior of a TerrainComponent. */
struct TerrainSettings {
	/**
	 * Grid cells per chunk edge: a power of two. The height field must be
	 * (chunks * chunkQuads + 1) samples along each axis.
	 */
	uint32_t chunkQuads = 32;
	/** Levels of detail (level L draws every 2^L-th vertex); 2^lodLevels <= chunkQuads. */
	uint32_t lodLevels = 4;
	/** Viewer distance at which level 1 starts; each further level doubles it. */
	float lodDistance = 60.0f;
	/** Adds a static heightfield collider per chunk. */
	bool collision = true;
	/** Whether the chunks cast shadows. */
	bool castShadows = true;
	/**
	 * Height in meters of walls hanging from every chunk's edges, hiding gaps
	 * toward ground drawn at another resolution. 0 adds none.
	 */
	float skirtDepth = 0.0f;
};

/** Chunk data computed ahead of init(), possibly on another thread. */
struct BIRD_NO_EXPORT TerrainBuild {
	std::vector<TerrainChunkGeometry> chunks;
	/** Collision shape per chunk; empty without collision. */
	std::vector<CollisionShape> shapes;
};

struct TerrainIndexSet;

/**
 * Chunked heightmap terrain with geomipmapped, crack-free level of detail,
 * splat texturing, physics colliders, height queries and navmesh baking.
 *
 * Attach it to a Scene object; it creates one child object per chunk, each
 * with a MeshComponent (and a static heightfield RigidBodyComponent when
 * collision is on). The terrain spans the owner's position + [0, sizeX] x
 * [0, sizeZ]. The owner's rotation and scale are ignored. After init, a
 * change in the owner's world translation moves every chunk by the same
 * delta. Height edits rebuild the affected chunk meshes and, when collision
 * is on, their static heightfield shapes. Navigation meshes stay stale
 * until the caller bakes again.
 *
 * Every frame (while the simulation runs) the component follows the owner,
 * rebuilds dirty chunks, picks each chunk's level of detail from the active
 * camera (neighbors stay within one level, shared edges stitch), and uploads
 * splat-map edits.
 */
class TerrainComponent : public ProcessScriptComponent {
   public:
	/**
	 * @throws std::invalid_argument when a pointer is null, chunkQuads and
	 *         lodLevels are inconsistent, the field's sample counts are
	 *         not (chunks * chunkQuads + 1), or collision is on while
	 *         chunkQuads is below 4 (a Jolt heightfield needs at least
	 *         four samples along a side).
	 */
	TerrainComponent(std::shared_ptr<HeightField> heights,
					 std::shared_ptr<TerrainMaterial> material,
					 const TerrainSettings& settings = {});
	~TerrainComponent() override;

	/**
	 * Builds the chunks.
	 *
	 * @throws std::logic_error when the owner is not a Scene.
	 */
	void init() override;
	void deinit() override;
	void process(float delta) override;

	/**
	 * Re-selects every chunk's level of detail for a viewer, re-uploading
	 * only chunks whose level or stitching changed. process() calls this
	 * with the active camera; call it directly to drive LOD yourself.
	 *
	 * @param viewerWorld Viewer position in world space.
	 * @return Number of chunks whose index list changed.
	 */
	uint32_t updateLod(const WorldVector3& viewerWorld);

	/**
	 * Computes every chunk's vertices and collision shape. Pure CPU work, for
	 * any thread. @throws std::invalid_argument for an invalid chunk layout.
	 */
	BIRD_NO_EXPORT static TerrainBuild prepareBuild(
			const HeightField& heights, const TerrainSettings& settings);

	/**
	 * Hands over a prepared build. init() then creates no chunks: call
	 * buildNextChunk() until it returns true, a few per frame.
	 * @throws std::invalid_argument when the build does not match the layout.
	 */
	BIRD_NO_EXPORT void setPreparedBuild(TerrainBuild build);
	/** Creates one chunk of a prepared build. @return True when all exist. */
	BIRD_NO_EXPORT bool buildNextChunk();

	/** Leaves level-of-detail selection to applyLods(). */
	BIRD_NO_EXPORT void setLodManaged(bool managed) {
		m_lodManaged = managed;
	}
	/** Shows or hides one existing chunk. Collision is unaffected. */
	BIRD_NO_EXPORT void setChunkVisible(uint32_t x, uint32_t z, bool visible);
	/** Applies levels chosen elsewhere. @return Chunks whose index list changed. */
	BIRD_NO_EXPORT uint32_t applyLods(const TerrainLodSelection& selection);
	BIRD_NO_EXPORT TerrainLodLayout getLodLayout() const {
		return lodLayout();
	}
	/** Lowest and highest sample, relative to the origin. */
	BIRD_NO_EXPORT Vector2 getHeightRange() const {
		return {m_minHeight, m_maxHeight};
	}

	/** Terrain height at a world-space XZ position (clamped to the terrain). */
	float getHeightAt(double worldX, double worldZ) const;

	/** Terrain surface normal at a world-space XZ position. */
	Vector3 getNormalAt(double worldX, double worldZ) const;

	/**
	 * Closest hit against the full-resolution heightfield, in world space.
	 * The direction is normalized internally. Coarse levels of detail are
	 * not consulted. Before init the origin is zero, so the ray is in the
	 * field's local space.
	 *
	 * @throws std::invalid_argument as HeightField::raycast.
	 */
	std::optional<HeightFieldHit> raycast(
			const WorldVector3& origin, const Vector3& direction, float maxDistance) const;

	/**
	 * Paints the splat map with a round brush in world meters. The brush is
	 * circular on the ground even when the terrain is not square.
	 *
	 *
	 * @param worldPosition Brush center (Y ignored).
	 * @param radius Brush radius in meters.
	 * @throws std::out_of_range / std::invalid_argument as
	 *         TerrainSplatMap::paint.
	 */
	void paintLayer(
			const WorldVector3& worldPosition, float radius, uint32_t layer, float strength);

	/**
	 * Bakes a navmesh from the terrain surface at one level of detail
	 * (coarser levels bake faster, finer ones follow the ground closer).
	 *
	 * @throws std::invalid_argument when lod >= lodLevels.
	 * @throws std::runtime_error when Recast fails.
	 */
	_ref<NavMesh> buildNavMesh(const NavMeshBuildSettings& settings = {},
							   uint32_t lod = 1) const;

	uint32_t getChunkCountX() const { return m_chunksX; }
	uint32_t getChunkCountZ() const { return m_chunksZ; }
	float getChunkSize() const { return m_settings.chunkQuads * m_heights->getSpacing(); }

	/** Current level of detail of chunk (x, z); 0 before init. */
	uint8_t getChunkLod(uint32_t x, uint32_t z) const;

	/** Triangles currently drawn by all chunks. */
	size_t getTriangleCount() const;

	const TerrainSettings& getSettings() const { return m_settings; }
	const HeightField& getHeightField() const { return *m_heights; }
	HeightField& getHeightField() { return *m_heights; }
	TerrainMaterial& getMaterial() { return *m_material; }
	const TerrainMaterial& getMaterial() const { return *m_material; }

	/**
	 * World position of the terrain's (0, 0) corner. Zero before init, then
	 * the owner's translation, which process() keeps current.
	 */
	const WorldVector3& getOrigin() const {
		return m_origin;
	}

	float getLodDistance() const { return m_settings.lodDistance; }
	/**
	 * @throws std::invalid_argument when distance is not positive.
	 */
	void setLodDistance(float distance);
	bool getCollision() const { return m_settings.collision; }
	/**
	 * @throws std::logic_error when the chunks already exist and the value
	 *         would change. Passing the current value is allowed.
	 */
	void setCollision(bool enabled);
	bool getCastShadows() const { return m_settings.castShadows; }
	void setCastShadows(bool enabled);

	/** Scene-file path of the terrain package. Empty until a save assigns one. */
	const std::string& getAssetPath() const { return m_assetPath; }
	void setAssetPath(const std::string& path) { m_assetPath = path; }

	/**
	 * Chunks whose mesh a dirty sample rectangle must rebuild, including a
	 * one-sample halo so border normals stay shared. A sample that lands on
	 * a chunk boundary rebuilds both chunks. Ids are `z * chunksX + x`.
	 */
	BIRD_NO_EXPORT std::vector<uint32_t> chunksAffectedBy(uint32_t x0, uint32_t z0, uint32_t x1,
														 uint32_t z1) const;

	/** Records the path stored in a scene file. Safe to call while saving. */
	BIRD_NO_EXPORT void rememberAssetPath(const std::string& path) const { m_assetPath = path; }

   private:
	std::shared_ptr<Buffer<uint32_t>> sharedIndices(uint8_t lod, uint8_t stitchMask);
	TerrainLodLayout lodLayout() const;
	void followOwner();
	void rebuildDirty();
	static TerrainChunkGeometry chunkGeometry(const HeightField& heights,
			const TerrainSettings& settings, uint32_t chunkX, uint32_t chunkZ);
	void rebuildChunk(uint32_t chunkX, uint32_t chunkZ);
	void createChunk(uint32_t index, const TerrainChunkGeometry& geometry, CollisionShape shape);
	void finishBuild();

	std::shared_ptr<HeightField> m_heights;
	std::shared_ptr<TerrainMaterial> m_material;
	TerrainSettings m_settings;
	uint32_t m_chunksX = 0;
	uint32_t m_chunksZ = 0;
	WorldVector3 m_origin{0.0};
	float m_minHeight = 0.0f;
	float m_maxHeight = 0.0f;
	bool m_built = false;
	uint64_t m_appliedRevision = 0;
	mutable std::string m_assetPath;

	std::vector<WorldObject*> m_chunkObjects;
	std::vector<std::shared_ptr<Mesh>> m_chunkMeshes;
	/** Current (lod, stitch mask) per chunk; 0xFF marks "not uploaded". */
	std::vector<uint8_t> m_chunkLods;
	std::vector<uint8_t> m_chunkMasks;
	/** Index buffers, shared by every live terrain with the same chunk size. */
	std::shared_ptr<TerrainIndexSet> m_indices;
	TerrainBuild m_prepared;
	bool m_lodManaged = false;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINCOMPONENT_H
