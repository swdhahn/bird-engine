#ifndef BIRD_ML_GBUFFER_PASS_H
#define BIRD_ML_GBUFFER_PASS_H

#include <functional>
#include <vector>

#include "../MLRenderTargets.h"
#include "../MLSkinning.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

class MLRenderEncoder;

/**
 * Writes opaque and masked lit surfaces into the G-buffer, seeding the HDR
 * target with emissive light and the background with the clear color.
 */
class MLGBufferPass {
   public:
	/** @param skinning Shared palette block used by skinned draws. */
	MLGBufferPass(ResourceManager& resources, MLSkinningBlock& skinning);

	/**
	 * @param items Deferred bucket, sorted by material then depth.
	 * @param clearColor Linear background color.
	 * @param extraDraws Draws instanced geometry into the same targets.
	 */
	void execute(const std::vector<RenderItem>& items, const MLRenderTargets& targets,
			const Vector3& clearColor,
			const std::function<void(MLRenderEncoder&)>& extraDraws = nullptr);

   private:
	MLMeshPrograms m_programs;
};

}  // namespace bird::metal

#endif	// BIRD_ML_GBUFFER_PASS_H
