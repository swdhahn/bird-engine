#ifndef BIRD_FOLIAGE_SYSTEM_H
#define BIRD_FOLIAGE_SYSTEM_H

#include <cstdint>
#include <functional>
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
#include "FoliageScatter.h"
#include "FoliageTypes.h"
#include "RangeAllocator.h"

namespace bird {

class TerrainComponent;
class WorldObject;
struct CullingStats;

/** A foliage instance struck by FoliageSystem::raycast. */
struct FoliageHit {
	uint32_t prototypeId = 0;
	uint32_t instanceId = 0;
	/** Instance origin, world space. */
	WorldVector3 instancePosition{0.0};
	/** Point where the ray meets the instance's collision volume. */
	WorldVector3 point{0.0};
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
	 * Sets the world position instance coordinates are stored relative to
	 * (default: the world origin). Instances are single precision, so a
	 * system far from the world origin needs one near its plants.
	 * @throws std::logic_error when the system already holds instances.
	 */
	void setOrigin(const WorldVector3& origin);
	const WorldVector3& getOrigin() const {
		return m_origin;
	}

	/**
	 * Adds instances from eight floats each (FOLIAGE_INSTANCE_FLOATS):
	 * x, y, z relative to getOrigin(), yaw in radians, scale, tint in [0, 1], ground alignment in
	 * [0, 1] (no effect here, where the ground counts as level),
	 * a number in (0, 1] of the game's own for its vertex shader or 0 (see
	 * foliageOwnNumber() in foliage_vertex.glsl). A Dart Float32List crosses as one block copy.
	 *
	 * @return Id of the first instance added; ids are consecutive.
	 * @throws std::out_of_range for an unknown prototype.
	 * @throws std::invalid_argument when the list length is not a multiple
	 *         of eight, or a value is not finite, or a scale is <= 0.
	 */
	uint32_t addInstances(uint32_t prototypeId, const std::vector<float>& packed);

	/**
	 * As addInstances(), on sloping ground: each instance leans toward the
	 * ground's normal by its ground alignment.
	 * @param rises Two floats per instance: how many meters the ground rises
	 *        per meter along +X and along +Z.
	 * @throws As addInstances(), and std::invalid_argument when rises has
	 *         another length or a value that is not finite.
	 */
	uint32_t addInstancesOnSlopes(uint32_t prototypeId, const std::vector<float>& packed,
			const std::vector<float>& rises);

	/** Adds one upright instance. @return Its id. @throws as addInstances(). */
	uint32_t addInstance(
			uint32_t prototypeId, const WorldVector3& position, float yaw, float scale);

	/**
	 * Scatters a prototype over a terrain on a jittered grid, filtered by
	 * splat weight, slope and height. Deterministic for a given seed.
	 * @return Instances placed.
	 * @throws std::invalid_argument for a null terrain or bad settings.
	 * @throws std::out_of_range for an unknown prototype.
	 */
	uint32_t scatterOnTerrain(TerrainComponent* terrain, uint32_t prototypeId,
			const FoliageScatterSettings& settings);

	/**
	 * Adds instances that already carry ids unique within the prototype. Ids
	 * given out later continue above them. @throws std::out_of_range.
	 */
	BIRD_NO_EXPORT void insertInstances(
			uint32_t prototypeId, const std::vector<FoliageInstance>& instances);
	/** Makes ids given out later start at firstId or above. @throws std::out_of_range. */
	BIRD_NO_EXPORT void reserveIds(uint32_t prototypeId, uint32_t firstId);
	/** Copies of every instance of a prototype. @throws std::out_of_range. */
	BIRD_NO_EXPORT std::vector<FoliageInstance> collectInstances(uint32_t prototypeId) const;

	/** Removes one instance. @return False when it does not exist. */
	bool removeInstance(uint32_t prototypeId, uint32_t instanceId);

	/**
	 * Removes every instance whose origin lies within a sphere.
	 * @param prototypeId A prototype, or -1 for all of them.
	 * @return Instances removed.
	 */
	uint32_t removeInstancesInSphere(
			const WorldVector3& center, float radius, int32_t prototypeId = -1);

	/**
	 * Removes every instance within a horizontal distance of a point (a
	 * vertical cylinder of any height): what a ground brush erases.
	 * @param prototypeId A prototype, or -1 for all of them.
	 * @return Instances removed.
	 */
	uint32_t removeInstancesInRadius(
			const WorldVector3& center, float radius, int32_t prototypeId = -1);

	/**
	 * Counts instances within a horizontal distance of a point.
	 * @param prototypeId A prototype, or -1 for all of them.
	 */
	uint32_t countInstancesInRadius(
			const WorldVector3& center, float radius, int32_t prototypeId = -1) const;

	/** Removes every instance of a prototype. @throws std::out_of_range. */
	void clearInstances(uint32_t prototypeId);

	/** @throws std::out_of_range for an unknown prototype. */
	uint32_t getInstanceCount(uint32_t prototypeId) const;
	/** Instances across every prototype. */
	uint32_t getTotalInstanceCount() const;

	/** World position of an instance. @throws std::out_of_range when it does not exist. */
	WorldVector3 getInstancePosition(uint32_t prototypeId, uint32_t instanceId) const;

	/** Every instance of a prototype in the eight-float layout (C++ only). */
	BIRD_NO_EXPORT std::vector<float> getInstances(uint32_t prototypeId) const;

	/** Chunks currently holding instances of a prototype. */
	uint32_t getChunkCount(uint32_t prototypeId) const;

	/**
	 * Nearest instance hit by a ray, tested against each instance's
	 * collision capsule, or its bounding sphere when it has none. Works
	 * everywhere, whether or not collision bodies are built.
	 * @throws std::invalid_argument for a zero direction or negative distance.
	 */
	std::optional<FoliageHit> raycast(
			const WorldVector3& origin, const Vector3& direction, float maxDistance) const;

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

	/** Receives one contiguous run of records and its offset in the GPU buffer. */
	using GpuUpload =
			std::function<void(uint32_t offset, const FoliageInstanceGpu* records, uint32_t count)>;

	/**
	 * Image of a prototype's whole GPU buffer. Chunks occupy the ranges draws
	 * refer to; unused ranges between them are zero (scale 0). Empty for a
	 * removed prototype. O(instances); per-frame code uses flushGpuChanges().
	 */
	BIRD_NO_EXPORT std::vector<FoliageInstanceGpu> gpuInstances(uint32_t prototypeId);

	/** Records the prototype's GPU buffer must hold, after applying edits. */
	BIRD_NO_EXPORT uint32_t gpuCapacity(uint32_t prototypeId);

	/**
	 * Hands the records of changed chunks to upload(firstRecord, records,
	 * count), whole chunks at a time, until the budget is spent.
	 * O(records uploaded).
	 * @param budget Records that may still be uploaded; reduced accordingly.
	 * @return True when nothing is left to upload.
	 */
	BIRD_NO_EXPORT bool flushGpuChanges(
			uint32_t prototypeId, const GpuUpload& upload, uint32_t& budget);
	/** Marks every chunk changed, for a renderer that starts an empty buffer. */
	BIRD_NO_EXPORT void queueAllUploads(uint32_t prototypeId);

	/** Identifies the layer in a slot; a slot that was reloaded gets a new value. */
	BIRD_NO_EXPORT uint64_t layerIdentity(uint32_t prototypeId) const {
		return prototypeId < m_layers.size() ? m_layers[prototypeId].identity : 0;
	}

	/** The prototype in a slot, or null for a removed or unknown one (internal). */
	BIRD_NO_EXPORT FoliagePrototype* prototypeOrNull(uint32_t prototypeId) const {
		return prototypeId < m_layers.size() ? m_layers[prototypeId].prototype.get() : nullptr;
	}

	/** Changes whenever gpuInstances(prototypeId) does. */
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
		/** Range of the GPU buffer this chunk owns. */
		uint32_t gpuOffset = 0;
		uint32_t gpuCapacity = 0;
		WorldObject* collisionObject = nullptr;
		bool collisionDirty = false;
		/** Queued in Layer::dirtyChunks. */
		bool layoutDirty = false;
		/** Received instances that are not sorted yet (inside insertAll). */
		bool unsorted = false;
	};
	struct SuperCell {
		uint64_t key = 0;
		AABB bounds;
		std::vector<uint32_t> chunks;
	};
	struct Layer {
		_ref<FoliagePrototype> prototype;
		float chunkSize = 16.0f;
		std::vector<Chunk> chunks;
		std::unordered_map<uint64_t, uint32_t> chunkLookup;
		std::vector<SuperCell> superCells;
		std::unordered_map<uint64_t, uint32_t> superLookup;
		/** Cell keys of chunks edited since the last syncLayout(). */
		std::vector<uint64_t> dirtyChunks;
		/** Cell keys of chunks laid out but not handed to the renderer. */
		std::vector<uint64_t> pendingUploads;
		/** Cell keys of chunks that have a collision body. */
		std::vector<uint64_t> collisionChunks;
		RangeAllocator gpuRanges;
		uint32_t instanceCount = 0;
		/** Instance id to cell key; built on the first lookup by id. */
		mutable std::unordered_map<uint32_t, uint64_t> instanceChunk;
		mutable bool instanceIndexValid = false;
		uint64_t gpuRevision = 1;
		uint64_t identity = nextLayerIdentity();
		uint32_t nextId = 0;
	};
	static uint64_t nextLayerIdentity();

	Layer& layer(uint32_t prototypeId);
	const Layer& layer(uint32_t prototypeId) const;
	/** Adds instances, sorting each touched chunk once. O(n log n). */
	void insertAll(Layer& layer, const std::vector<FoliageInstance>& instances);
	/** Index of the chunk holding a cell, created when missing. */
	uint32_t chunkIndexFor(Layer& layer, int32_t x, int32_t z);
	static uint64_t keyOf(const Chunk& chunk);
	/** The chunk an instance lives in, or null. Builds the id index. */
	const Chunk* findInstanceChunk(const Layer& layer, uint32_t instanceId) const;
	void recomputeChunkBounds(const Layer& layer, Chunk& chunk) const;
	/** Gives edited chunks GPU ranges and refreshes their coarse cells. */
	void syncLayout(Layer& layer);
	static void recomputeSuperCell(Layer& layer, uint32_t superIndex);
	/** Removes a chunk; the last chunk takes its index. */
	void removeChunk(Layer& layer, uint32_t index);
	void eraseEmptyChunks(Layer& layer);
	static void queueLayout(Layer& layer, Chunk& chunk);
	void markEdited(Layer& layer, Chunk& chunk);
	uint32_t removeWhere(
			const WorldVector3& center, float radius, int32_t prototypeId, bool horizontal);
	float instanceRadius(const Layer& layer, const FoliageInstance& instance) const;
	Vector3 instanceCenter(const Layer& layer, const FoliageInstance& instance) const;

	void updateCollision();
	void buildCollision(Layer& layer, Chunk& chunk);
	void releaseCollision(Layer& layer, Chunk& chunk);
	void releaseAllCollision(Layer& layer);
	void releaseAllCollision();

	std::vector<Layer> m_layers;
	WorldVector3 m_origin{0.0};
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
