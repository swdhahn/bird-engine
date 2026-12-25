#ifndef BIRD_ML_FORWARD_PASS_H
#define BIRD_ML_FORWARD_PASS_H

#include <vector>

#include "../../../scene/components/ParticleEmitter.h"
#include "../../generic/RenderQueue.h"
#include "../MLParticleRenderer.h"
#include "../MLSkinning.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

/**
 * Shades what deferred shading cannot: unlit and force-forward opaque
 * materials, then alpha-blended and additive materials back to front,
 * followed by batched billboard particles. Expects the light, shadow, and
 * atlas bindings already in place.
 */
class MLForwardPass {
   public:
	/** @param skinning Shared palette block used by skinned draws. */
	MLForwardPass(ResourceManager& resources, MLSkinningBlock& skinning);

	/**
	 * @param queue Holds the ForwardOpaque and Transparent buckets.
	 * @param particleEmitters Emitters that passed frustum culling.
	 * @param cameraView Active camera view matrix, which billboards face.
	 * @param encoder The HDR pass.
	 */
	void execute(const RenderQueue& queue, const std::vector<ParticleEmitter*>& particleEmitters,
			const Matrix4& cameraView, const WorldVector3& renderOrigin, MLRenderEncoder& encoder);

   private:
	MLMeshPrograms m_programs;
	MLParticleRenderer m_particleRenderer;
};

}  // namespace bird::metal

#endif	// BIRD_ML_FORWARD_PASS_H
