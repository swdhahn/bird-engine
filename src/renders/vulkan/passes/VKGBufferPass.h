#ifndef BIRD_VK_GBUFFER_PASS_H
#define BIRD_VK_GBUFFER_PASS_H

#include <functional>
#include <vector>

#include "../../generic/RenderQueue.h"
#include "../VKRenderTargets.h"
#include "../VKSkinning.h"

namespace bird {
class ResourceManager;
}

namespace bird::vk {

/**
 * Writes opaque and masked lit surfaces to the G-buffer. Emissive color goes
 * to the HDR image, which starts from the environment's clear color.
 */
class VKGBufferPass {
   public:
	VKGBufferPass(ResourceManager& resources, VKSkinningBlock& skinning);

	/** @param extraDraws Draws instanced geometry (foliage) too; may be empty. */
	void execute(VKCommands& commands, const std::vector<RenderItem>& items,
			VKRenderTargets& targets, const Vector3& clearColor,
			const std::function<void()>& extraDraws = nullptr);

   private:
	VKMeshPrograms m_programs;
};

/** State shared by everything that draws into the G-buffer, except culling. */
VKRenderState gBufferState();

}  // namespace bird::vk

#endif	// BIRD_VK_GBUFFER_PASS_H
