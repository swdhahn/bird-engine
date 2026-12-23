#ifndef H_BIRD_MESH_COMPONENT
#define H_BIRD_MESH_COMPONENT

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../util/Constants.h"
#include "Component.h"

namespace bird {

class Mesh;
class Material;
class SpatialPartition;

/**
 * Renderer bookkeeping for a mesh component's entry in its scene's spatial
 * partition. Owned by the component, maintained by the GraphicsPipeline.
 */
struct BIRD_NO_EXPORT MeshSpatialProxy {
	/** Partition holding the proxy, or null when unpartitioned. */
	SpatialPartition* partition = nullptr;
	/** Proxy id inside partition. */
	uint32_t id = 0xFFFFFFFFu;
	/** Object transform revision the bounds were computed from (~0: stale). */
	uint64_t transformRevision = ~0ull;
	/** Sum of mesh bounds revisions plus mesh count (~0: stale). */
	uint64_t boundsSignature = ~0ull;
};

class SkeletalAnimationComponent;

/**
 * Positions of a mesh component inside the GraphicsPipeline's lists, so
 * registering and unregistering cost O(1). Maintained by the pipeline.
 */
struct BIRD_NO_EXPORT MeshRegistryEntry {
	static constexpr uint32_t kAbsent = 0xFFFFFFFFu;
	uint32_t registered = kAbsent;
	uint32_t dynamic = kAbsent;
	uint32_t pending = kAbsent;
	uint32_t unpartitioned = kAbsent;
	/** Skeletal animation of the host, valid for this component revision. */
	SkeletalAnimationComponent* skeletal = nullptr;
	uint32_t skeletalRevision = kAbsent;
};

/** How a MeshComponent's geometry feeds NavMesh::buildFromScene. */
enum class NavContribution : uint8_t {
	/**
	 * Walkable where flat enough, except geometry that cannot be static
	 * ground: skinned meshes and meshes with a Transparent or Additive
	 * material (water, glass, effects).
	 */
	Auto = 0,
	/** Always rasterized; walkable where the slope allows. */
	Walkable = 1,
	/** Blocks agents but is never walkable (rocks, props, walls). */
	Obstacle = 2,
	/** Not baked at all (grass, decoration, effects). */
	Ignore = 3
};

/**
 * 3D mesh rendering component attached to a WorldObject.
 *
 * Holds one or more shared Mesh references. Automatically registers itself
 * with the active GraphicsPipeline during init() and unregisters during deinit(),
 * submitting its meshes for rendering whenever its host entity is in an active scene.
 */
class MeshComponent : public Component {
   public:
	/**
	 * Creates a mesh component by loading a model asset via ResourceManager.
	 * @param path File path to the 3D model (e.g. .glb, .obj, .fbx).
	 */
	MeshComponent(std::string path);

	/**
	 * Creates a mesh component with an existing collection of shared meshes.
	 */
	MeshComponent(std::vector<_ref<Mesh>> meshes);

	/**
	 * Creates a mesh component containing a single shared mesh.
	 */
	MeshComponent(_ref<Mesh> meshes);

	/**
	 * Registers this component with the active GraphicsPipeline.
	 */
	void init() override;

	/**
	 * Unregisters this component from the active GraphicsPipeline.
	 */
	void deinit() override;

	BIRD_NO_EXPORT void _onStaticHostChanged() override;

	void process(float delta);

	/** Returns the collection of meshes associated with this component. */
	std::vector<_ref<Mesh>>& getMeshes();

	/** @return Number of meshes (one material each). */
	int getMeshCount();

	/**
	 * Returns the material one mesh renders with: this component's override
	 * when set, otherwise the mesh's own material.
	 * @throws std::out_of_range for an invalid index.
	 */
	_ref<Material> getMaterial(int meshIndex);

	/**
	 * Overrides the material of one mesh for this component only; meshes
	 * loaded from one model are shared, so the mesh itself is untouched.
	 * Passing null restores the mesh's own material.
	 * @throws std::out_of_range for an invalid index.
	 */
	void setMaterial(int meshIndex, _ref<Material> material);

	/** Overrides the material of every mesh of this component. */
	void setAllMaterials(_ref<Material> material);

	/** Returns the source asset path if constructed from a model file, or empty string. */
	const std::string& getAssetPath() const { return m_assetPath; }

	/** Records the source asset path associated with this mesh component. */
	void setAssetPath(const std::string& path) { m_assetPath = path; }

	/** Per-mesh overrides; empty or null entries use the mesh's own material. */
	BIRD_NO_EXPORT const std::vector<_ref<Material>>& getMaterialOverrides() const {
		return m_materialOverrides;
	}

	/** Sets how this mesh feeds navigation baking (default Auto). */
	void setNavContribution(NavContribution contribution) {
		m_navContribution = contribution;
	}
	NavContribution getNavContribution() const { return m_navContribution; }

	/** The renderer's partition entry for this component (internal). */
	BIRD_NO_EXPORT MeshSpatialProxy& _spatialProxy() { return m_spatialProxy; }

	/** The renderer's list positions for this component (internal). */
	BIRD_NO_EXPORT MeshRegistryEntry& _registryEntry() {
		return m_registryEntry;
	}

   protected:
	std::string m_assetPath;
	std::vector<_ref<Mesh>> m_meshes;
	/** Per-mesh overrides; empty or null entries fall back to the mesh. */
	std::vector<_ref<Material>> m_materialOverrides;
	NavContribution m_navContribution = NavContribution::Auto;
	MeshSpatialProxy m_spatialProxy;
	MeshRegistryEntry m_registryEntry;
};

}  // namespace bird

#endif	// !H_BIRD_MESH_COMPONENT
