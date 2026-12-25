#ifndef BIRD_HOST_BACKEND_H
#define BIRD_HOST_BACKEND_H

#include "GraphicsBackend.h"

namespace bird {

/**
 * Backend of GRAPHICS_PIPELINE_NONE: buffers, textures and meshes that live
 * on the CPU only, for dedicated servers, tools and tests.
 */
class HostBackend final : public GraphicsBackend {
   public:
	const char* name() const override;
	std::unique_ptr<RawBuffer> createBuffer(
			BufferMode mode, void* data, size_t count, uint16_t elementSize) override;
	std::shared_ptr<Texture> createTexture(TextureDescription description) override;
	std::shared_ptr<Mesh> createMesh(MeshStreams streams) override;
};

}  // namespace bird

#endif	// BIRD_HOST_BACKEND_H
