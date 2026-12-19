#ifndef BIRD_FOLIAGE_LOD_GENERATOR_H
#define BIRD_FOLIAGE_LOD_GENERATOR_H

#include <cstdint>
#include <memory>
#include <vector>

#include "../util/Constants.h"

namespace bird {

class Mesh;

namespace foliage {

/**
 * Builds a simplified copy of a mesh with meshoptimizer: topology-aware
 * simplification first, then, when that cannot reach the target (alpha-tested
 * leaf cards rarely can), sloppy simplification. The index order is then
 * optimized for the post-transform vertex cache. Vertex streams are shared
 * by value with the source; the material is the source's.
 *
 * @param source Mesh whose CPU-side positions and indices are available.
 * @param ratio Target fraction of the source triangles, in (0, 1].
 * @return The simplified mesh, or the source itself when it has fewer
 *         than 8 triangles or no CPU copy of its data.
 * @throws std::invalid_argument when ratio is outside (0, 1].
 */
BIRD_NO_EXPORT std::shared_ptr<Mesh> simplifyMesh(const std::shared_ptr<Mesh>& source, float ratio);

/** Triangles of a mesh (index count / 3), 0 without indices. */
BIRD_NO_EXPORT uint32_t triangleCount(const Mesh& mesh);

}  // namespace foliage

}  // namespace bird

#endif	// BIRD_FOLIAGE_LOD_GENERATOR_H
