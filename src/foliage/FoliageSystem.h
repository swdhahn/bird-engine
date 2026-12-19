#ifndef BIRD_FOLIAGE_SYSTEM_H
#define BIRD_FOLIAGE_SYSTEM_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../physics/PhysicsLayers.h"
#include "../renders/generic/Bounds.h"
#include "../scene/components/ProcessScript.h"
#include "../util/Constants.h"
#include "FoliageCulling.h"
#include "FoliagePrototype.h"
#include "FoliageTypes.h"

namespace bird {

class TerrainComponent;
class WorldObject;
struct CullingStats;

/** Rules for scattering a prototype over a terrain. */
struct FoliageScatterSettings {
	/** Instances per square meter where every rule passes (> 0). */
	float density = 4.0f;
	/** Terrain splat layer (0 to 3) whose weight gates placement; -1 ignores the splat map. */
	int32_t splatLayer = -1;
	/** Splat weight at which placement probability reaches 1; lower weights thin linearly. */
	float splatWeightForFull = 0.6f;
	/** Steepest ground accepted, in degrees. */
	float maxSlopeDegrees = 35.0f;
	/** Lowest accepted ground height (world meters). */
	float minHeight = -1.0e9f;
	/** Highest accepted ground height (world meters). */
	float maxHeight = 1.0e9f;
	/** Smallest instance scale. */
	float minScale = 0.8f;
	/** Largest instance scale. */
	float maxScale = 1.2f;
	/** How far instances tilt toward the ground normal, in [0, 1]. */
	float groundAlignment = 0.6f;
	/** Seed: the same seed and terrain always produce the same placement. */
	uint32_t seed = 1;
	/** Upper bound on instances placed by one call (guards against runaway density). */
	uint32_t maxInstances = 4000000;
	/** World-space XZ minimum of the area to cover (default: the whole terrain). */
	Vector2 areaMin{-1.0e9f, -1.0e9f};
	/** World-space XZ maximum of the area to cover (default: the whole terrain). */
	Vector2 areaMax{1.0e9f, 1.0e9f};
};

/** A foliage instance struck by FoliageSystem::raycast. */
struct FoliageHit {
	uint32_t prototypeId = 0;
	uint32_t instanceId = 0;
	/** Instance origin, world space. */
	Vector3 instancePosition{0.0f};
	/** Point where the ray meets the instance's collision volume. */
	Vector3 point{0.0f};
	float distance = 0.0f;
};

/**
 * Renders and manages foliage: grass, flowers, bushes and trees placed in
 * the millions, drawn with instancing.
 *
 * Attach one to a Scene object. Instances group by prototype into chunks
 * on a grid (16 m for small plants, 64 m for trees); inside every chunk
 * they are stored sorted by a stable random rank, so drawing a chunk's
 * first N instances draws a uniform random subset. That makes the density
 * falloff free on the CPU: each frame a chunk draws the prefix its nearest
 * point needs, and the vertex shader fades every instance by its own
 * distance, so thinning never shows a step.
 *
 * Culling is hierarchical (coarse cells, then chunks) against the camera
 * frustum and every shadow view; levels of detail and impostors cross-fade
 * with complementary dither, and shadows sway with the leaves. Solid
 * prototypes collide through one static compound body per chunk, built
 * only near the camera and FoliageInteractors.
 *
 * Complexity per view: O(c + d) for c coarse cells and chunks visited and
 * d draws emitted; independent of the instance count.
 */
class FoliageSystem : public ProcessScriptComponent {
   public:
	FoliageSystem();
	~FoliageSystem() override;

	/**
	 * Registers with the renderer.
	 * @throws std::logic_error when the owner is not a Scene.
	 */
	void init() override;
	void deinit() override;
	/** Streams collision chunks around the camera and interactors. */
	void process(float delta) override;

	// -------------------------------------------------------- prototypes

	/**
	 * Adds a prototype; its chunk size is fixed from here on.
	 * @return The prototype id used by every other call.
	 * @throws std::invalid_argument when the prototype is null.
	 */
	uint32_t addPrototype(_ref<FoliagePrototype> prototype);

	/** Number of prototype slots (removed prototypes keep their slot). */
	uint32_t getPrototypeCount() const {
		return static_cast<uint32_t>(m_layers.size());
	}

	/** @throws std::out_of_range for an unknown id. */
	_ref<FoliagePrototype> getPrototype(uint32_t prototypeId) const;

	/** Removes a prototype and every instance of it. @throws std::out_of_range. */
	void removePrototype(uint32_t prototypeId);

	// --------------------------------------------------------- instances

	/**
	 * Adds instances from eight floats each (FOLIAGE_INSTANCE_FLOATS):
	 * x, y, z, yaw in radians, scale, tint in [0, 1], ground alignment in
	 * [0, 1] (tilts toward +Y here; scatterOnTerrain aligns to the ground),
	 * reserved. A Dart Float32List crosses as one block copy.
	 *
	 * @return Id of the first instance added; ids are consecutive.
	 * @throws std::out_of_range for an unknown prototype.
	 * @throws std::invalid_argument when the list length is not a multiple
	 *         of eight, or a value is not finite, or a scale is <= 0.
	 */
	uint32_t addInstances(uint32_t prototypeId, const std::vector<float>& packed);

	/** Adds one upright instance. @return Its id. @throws as addInstances(). */
	uint32_t addInstance(uint32_t prototypeId, const Vector3& position, float yaw, float scale);

	/**
	 * Scatters a prototype over a terrain on a jittered grid, filtered by
	 * splat weight, slope and height. Deterministic for a given seed.
	 * @return Instances placed.
	 * @throws std::invalid_argument for a null terrain or bad settings.
	 * @throws std::out_of_range for an unknown prototype.
	 */
	uint32_t scatterOnTerrain(TerrainComponent* terrain, uint32_t prototypeId,
			const FoliageScatterSettings& settings);

	/** Removes one instance. @return False when it does not exist. */
	bool removeInstance(uint32_t prototypeId, uint32_t instanceId);

	/**
	 * Removes every instance whose origin lies within a sphere.
	 * @param prototypeId A prototype, or -1 for all of them.
	 * @return Instances removed.
	 */
	uint32_t removeInstancesInSphere(const Vector3& center, float radius, int32_t prototypeId = -1);

	/**
	 * Removes every instance within a horizontal distance of a point (a
	 * vertical cylinder of any height): what a ground brush erases.
	 * @param prototypeId A prototype, or -1 for all of them.
	 * @return Instances removed.
	 */
	uint32_t removeInstancesInRadius(const Vector3& center, float radius, int32_t prototypeId = -1);

	/**
	 * Counts instances within a horizontal distance of a point.
	 * @param prototypeId A prototype, or -1 for all of them.
	 */
	uint32_t countInstancesInRadius(
			const Vector3& center, float radius, int32_t prototypeId = -1) const;

	/** Removes every instance of a prototype. @throws std::out_of_range. */
	void clearInstances(uint32_t prototypeId);

	/** @throws std::out_of_range for an unknown prototype. */
	uint32_t getInstanceCount(uint32_t prototypeId) const;
	/** Instances across every prototype. */
	uint32_t getTotalInstanceCount() const;

	/** World position of an instance. @throws std::out_of_range when it does not exist. */
	Vector3 getInstancePosition(uint32_t prototypeId, uint32_t instanceId) const;

	/** Every instance of a prototype in the eight-float layout (C++ only). */
	BIRD_NO_EXPORT std::vector<float> getInstances(uint32_t prototypeId) const;

	/** Chunks currently holding instances of a prototype. */
	uint32_t getChunkCount(uint32_t prototypeId) const;

	/**
	 * Nearest instance hit by a ray, tested against each instance's
	 * collision capsule (or its bounding sphere when it has none). Works
	 * everywhere, whether or not collision bodies are built.
	 * @throws std::invalid_argument for a zero direction or negative distance.
	 */
	std::optional<FoliageHit> raycast(
			const Vector3& origin, const Vector3& direction, float maxDistance) const;

	// --------------------------------------------------------- collision

	/** Distance from the camera and interactors within which solid chunks get bodies (default 128).
	 */
	void setCollisionRadius(float meters);
	float getCollisionRadius() const {
		return m_collisionRadius;
	}
	/** Collision bodies currently built. */
	uint32_t getCollisionChunkCount() const;
	/** Physics layers of foliage bodies (default layer 5) and what they collide with. */
	void setCollisionLayers(PhysicsLayerMask layers, PhysicsLayerMask mask);
	PhysicsLayerMask getCollisionLayers() const {
		return m_collisionLayers;
	}

	// ------------------------------------------------------------ trample

	/**
	 * Enables the trample map: interactors leave trails through grass that
	 * recover over time. Off by default.
	 */
	void setTrampleEnabled(bool enabled);
	bool isTrampleEnabled() const {
		return m_trampleEnabled;
	}
	/** Side of the square region around the camera the map covers (default 64 m). */
	void setTrampleExtent(float meters);
	float getTrampleExtent() const {
		return m_trampleExtent;
	}
	/** Seconds a trail takes to recover (default 6). */
	void setTrampleRecoveryTime(float seconds);
	float getTrampleRecoveryTime() const {
		return m_trampleRecovery;
	}

	// -------------------------------------------------------- persistence

	/**
	 * Writes every prototype (by model and shader paths) and instance to a
	 * BFOL package.
	 * @throws std::logic_error when a prototype was built from in-memory meshes.
	 * @throws std::runtime_error when the file cannot be written.
	 */
	void saveToFile(const std::string& path) const;

	/**
	 * Replaces every prototype and instance with a BFOL package's.
	 * @throws std::runtime_error when the file is missing or malformed.
	 */
	void loadFromFile(const std::string& path);

	/** Path of the package this system was loaded from or last saved to. */
	const std::string& getAssetPath() const {
		return m_assetPath;
	}
	BIRD_NO_EXPORT void rememberAssetPath(const std::string& path) const {
		m_assetPath = path;
	}

	// --------------------------------------------------- renderer interface

	/**
	 * Appends this view's draws, sorted by prototype then level.
	 * @param impostorReady Per prototype id: whether its impostor can draw.
	 */
	BIRD_NO_EXPORT void buildDrawList(const FoliageView& view,
			const std::vector<bool>& impostorReady, std::vector<FoliageDraw>& out,
			CullingStats* stats);

	/**
	 * A prototype's instances in GPU layout, chunk after chunk (layout is
	 * rebuilt lazily after edits). Empty for a removed prototype.
	 */
	BIRD_NO_EXPORT const std::vector<FoliageInstanceGpu>& gpuInstances(uint32_t prototypeId);

	/** The prototype in a slot, or null for a removed or unknown one (internal). */
	BIRD_NO_EXPORT FoliagePrototype* prototypeOrNull(uint32_t prototypeId) const {
		return prototypeId < m_layers.size() ? m_layers[prototypeId].prototype.get() : nullptr;
	}

	/** Bumped whenever gpuInstances(prototypeId) changes. */
	BIRD_NO_EXPORT uint64_t gpuRevision(uint32_t prototypeId) const;

	/** Bumped by any change to prototypes (added, removed, replaced). */
	BIRD_NO_EXPORT uint64_t getPrototypeRevision() const {
		return m_prototypeRevision;
	}

   private:
	struct Chunk {
		int32_t x = 0;
		int32_t z = 0;
		std::vector<FoliageInstance> instances;	 // sorted by rank
		AABB bounds;
		uint32_t gpuOffset = 0;
		WorldObject* collisionObject = nullptr;
		bool collisionDirty = false;
	};
	struct SuperCell {
		AABB bounds;
		std::vector<uint32_t> chunks;
	};
	struct Layer {
		_ref<FoliagePrototype> prototype;
		float chunkSize = 16.0f;
		std::vector<Chunk> chunks;
		std::unordered_map<uint64_t, uint32_t> chunkLookup;
		std::unordered_map<uint32_t, uint64_t> instanceChunk;
		std::unordered_map<uint64_t, SuperCell> superCells;
		std::vector<FoliageInstanceGpu> gpu;
		uint64_t gpuRevision = 1;
		bool layoutDirty = true;
		uint32_t nextId = 0;
	};

	Layer& layer(uint32_t prototypeId);
	const Layer& layer(uint32_t prototypeId) const;
	void insert(Layer& layer, const FoliageInstance& instance);
	Chunk& chunkFor(Layer& layer, const Vector3& position);
	void recomputeChunkBounds(const Layer& layer, Chunk& chunk) const;
	void rebuildLayout(Layer& layer);
	void eraseEmptyChunks(Layer& layer);
	void markEdited(Layer& layer, Chunk& chunk);
	uint32_t removeWhere(const Vector3& center, float radius, int32_t prototypeId, bool horizontal);
	float instanceRadius(const Layer& layer, const FoliageInstance& instance) const;
	Vector3 instanceCenter(const Layer& layer, const FoliageInstance& instance) const;

	void updateCollision();
	void buildCollision(Layer& layer, Chunk& chunk);
	void releaseCollision(Chunk& chunk);
	void releaseAllCollision();

	std::vector<Layer> m_layers;
	float m_collisionRadius = 128.0f;
	PhysicsLayerMask m_collisionLayers = 0x20;	// layer 5
	PhysicsLayerMask m_collisionMask = kAllPhysicsLayers;
	bool m_trampleEnabled = false;
	float m_trampleExtent = 64.0f;
	float m_trampleRecovery = 6.0f;
	mutable std::string m_assetPath;
	uint64_t m_prototypeRevision = 1;
	bool m_registered = false;
};

}  // namespace bird

#endif	// BIRD_FOLIAGE_SYSTEM_H
