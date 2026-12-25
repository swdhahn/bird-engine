#ifndef BIRD_ML_PARTICLE_RENDERER_H
#define BIRD_ML_PARTICLE_RENDERER_H

#include <cstddef>
#include <memory>
#include <vector>

#include "../../scene/components/ParticleEmitter.h"
#include "MLRenderEncoder.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

/**
 * Draws ParticleEmitter billboards, one draw per emitter, against the scene
 * depth without writing it. Vertices go through the frame arena; the index
 * pattern is shared and grows geometrically.
 */
class MLParticleRenderer {
   public:
	explicit MLParticleRenderer(ResourceManager& resources);

	/**
	 * @param emitters Emitters that passed frustum culling this frame.
	 * @param cameraView Active camera view matrix, which billboards face.
	 */
	void draw(const std::vector<ParticleEmitter*>& emitters, const Matrix4& cameraView,
			const WorldVector3& renderOrigin, MLRenderEncoder& encoder);

   private:
	void ensureIndexCapacity(size_t quadCount);

	std::shared_ptr<Shader> m_shader;
	std::shared_ptr<Texture> m_white;
	id<MTLBuffer> m_indices = nil;
	size_t m_indexedQuads = 0;
};

}  // namespace bird::metal

#endif	// BIRD_ML_PARTICLE_RENDERER_H
