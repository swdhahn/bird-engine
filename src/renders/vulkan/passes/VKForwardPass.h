#ifndef BIRD_VK_FORWARD_PASS_H
#define BIRD_VK_FORWARD_PASS_H

#include <vector>

#include "../../generic/RenderQueue.h"
#include "../VKParticleRenderer.h"
#include "../VKSkinning.h"

namespace bird::vk {

/**
 * Shades what deferred shading cannot: unlit and force-forward opaque
 * materials, then alpha-blended and additive materials back to front, then
 * particles. Expects lights, shadows and fog to be bound.
 */
class VKForwardPass {
   public:
	VKForwardPass(VKContext& context, ResourceManager& resources, VKSkinningBlock& skinning);

	/**
	 * Draws while rendering to VKRenderTargets::hdrPass(), which must write
	 * depth when the queue holds opaque items.
	 * @param emitters Visible particle emitters.
	 * @param cameraView View matrix, for the orientation of particles.
	 */
	void execute(VKCommands& commands, const RenderQueue& queue,
			const std::vector<ParticleEmitter*>& emitters, const Matrix4& cameraView,
			const WorldVector3& renderOrigin);

   private:
	void drawTransparent(VKCommands& commands, const std::vector<RenderItem>& items);

	VKMeshPrograms m_programs;
	VKParticleRenderer m_particles;
};

}  // namespace bird::vk

#endif	// BIRD_VK_FORWARD_PASS_H
