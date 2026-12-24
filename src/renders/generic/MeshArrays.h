#ifndef BIRD_MESHARRAYS_H
#define BIRD_MESHARRAYS_H

#include <cstdint>
#include <memory>
#include <vector>

#include "../../util/Constants.h"
#include "Material.h"
#include "Mesh.h"

namespace bird {

/**
 * Builds a triangle mesh from raw vertex arrays, for geometry generated at
 * runtime (scripts, procedural tools). Attach the result with a
 * MeshComponent. Missing normals are computed as smooth, area-weighted
 * vertex normals; missing texture coordinates default to zero.
 *
 * Runs in O(V + I) for V vertices and I indices.
 *
 * @param positions Vertex positions as xyz triplets; every value finite.
 * @param indices Triangle list, three indices per triangle, each below the
 * vertex count.
 * @param material Material the mesh renders with; a mesh without one is
 * never drawn, so it is required.
 * @param normals Optional xyz triplet per vertex; empty computes smooth
 * normals.
 * @param textureCoords Optional uv pair per vertex; empty leaves them zero.
 * @param tangents Optional xyzw per vertex; empty leaves them zero.
 * @return The new mesh, uploaded to the active graphics backend.
 * @throws std::invalid_argument when an array is empty, misaligned, sized
 * inconsistently, holds a non-finite value, or references a missing vertex,
 * or when material is null.
 */
std::shared_ptr<Mesh> createMeshFromArrays(const std::vector<float>& positions,
		const std::vector<uint32_t>& indices, std::shared_ptr<Material> material,
		const std::vector<float>& normals = {}, const std::vector<float>& textureCoords = {},
		const std::vector<float>& tangents = {});

/**
 * Area-weighted smooth vertex normals for an indexed triangle list. A vertex
 * whose adjacent triangles are all degenerate receives +Y.
 *
 * @param positions Vertex positions as xyz triplets.
 * @param indices Triangle list; each index must be below the vertex count.
 * @return Unit normals, one xyz triplet per vertex.
 */
BIRD_NO_EXPORT std::vector<float> computeSmoothNormals(
		const std::vector<float>& positions, const std::vector<uint32_t>& indices);

}  // namespace bird

#endif	// BIRD_MESHARRAYS_H
