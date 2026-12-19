#ifndef BIRD_ANIMATION_SKINNED_MESH_ARRAYS_H
#define BIRD_ANIMATION_SKINNED_MESH_ARRAYS_H

#include <cstdint>
#include <memory>
#include <vector>

#include "../../renders/generic/Material.h"
#include "../../renders/generic/Mesh.h"
#include "../../util/Constants.h"

namespace bird {

class SkeletalAnimationComponent;

/**
 * Builds a skinned mesh from raw vertex arrays, for procedural characters
 * whose skeleton comes from SkeletalAnimationComponent's joint-array
 * constructor. Pair the mesh's MeshComponent with that component on the same
 * object: the renderer skins it with the component's palette, and culls it
 * with posed bounds from per-joint radii computed here.
 *
 * Positions are in the skeleton's bind pose (model space of the owner).
 *
 * @param positions xyz per vertex.
 * @param indices Triangle list into the vertices.
 * @param material Material to render with; required.
 * @param normals Optional xyz per vertex; empty computes smooth normals.
 * @param textureCoords Optional uv per vertex; empty leaves them zero.
 * @param joints Four joint indices per vertex.
 * @param weights Four weights per vertex, normalized here so each vertex's
 *        weights sum to one.
 * @param skeleton The component whose skeleton the joints index; required.
 * @return The new mesh, uploaded to the active graphics backend.
 * @throws std::invalid_argument for anything createMeshFromArrays rejects,
 *         a null skeleton, joint or weight arrays not four per vertex, a
 *         joint outside the skeleton (or above 65535), or a vertex whose
 *         weights are negative, non-finite or all zero.
 */
std::shared_ptr<Mesh> createSkinnedMeshFromArrays(const std::vector<float>& positions,
		const std::vector<uint32_t>& indices, std::shared_ptr<Material> material,
		const std::vector<float>& normals, const std::vector<float>& textureCoords,
		const std::vector<uint32_t>& joints, const std::vector<float>& weights,
		const SkeletalAnimationComponent* skeleton);

}  // namespace bird

#endif	// BIRD_ANIMATION_SKINNED_MESH_ARRAYS_H
