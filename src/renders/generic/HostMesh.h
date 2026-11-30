#ifndef BIRD_HOSTMESH_H
#define BIRD_HOSTMESH_H

#include "Mesh.h"

namespace bird {

/**
 * Mesh for GRAPHICS_PIPELINE_NONE: CPU data only, never drawn. See
 * HostRawBuffer.
 */
class HostMesh final : public Mesh {
   public:
	using Mesh::Mesh;
	void updateMesh() override {}
};

}  // namespace bird

#endif	// BIRD_HOSTMESH_H
