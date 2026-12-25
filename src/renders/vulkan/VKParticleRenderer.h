#ifndef BIRD_VK_PARTICLE_RENDERER_H
#define BIRD_VK_PARTICLE_RENDERER_H

#include <memory>
#include <vector>

#include "../../scene/components/ParticleEmitter.h"
#include "VKContext.h"

namespace bird {
class ResourceManager;
class Shader;
}  // namespace bird

namespace bird::vk {

/**
 * Draws particle emitters as camera-facing quads. Vertices go to frame
 * memory; one index buffer serves every emitter.
 */
class VKParticleRenderer {
   public:
	VKParticleRenderer(VKContext& context, ResourceManager& resources);

	/** Blends every emitter over the present target, tested against its depth. */
	void draw(VKCommands& commands, const std::vector<ParticleEmitter*>& emitters,
			const Matrix4& cameraView, const WorldVector3& renderOrigin);

   private:
	void ensureIndices(size_t quadCount);

	VKContext& m_context;
	std::shared_ptr<Shader> m_shader;
	/** Bound for emitters without a texture. */
	std::unique_ptr<VKImage> m_white;
	std::unique_ptr<VKStorage> m_indices;
	size_t m_indexedQuads = 0;
};

}  // namespace bird::vk

#endif	// BIRD_VK_PARTICLE_RENDERER_H
