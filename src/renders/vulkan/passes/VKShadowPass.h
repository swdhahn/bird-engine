#ifndef BIRD_VK_SHADOW_PASS_H
#define BIRD_VK_SHADOW_PASS_H

#include <functional>
#include <vector>

#include "../../generic/DrawBatches.h"
#include "../../generic/RenderQueue.h"
#include "../../generic/ShadowPlanner.h"
#include "../VKContext.h"
#include "../VKSkinning.h"

namespace bird {
class ResourceManager;
}

namespace bird::vk {

/**
 * Renders shadow-caster depth into the directional and local atlases, each in
 * one pass, and binds them and the shadow block (binding 3) for the lighting
 * and forward passes.
 */
class VKShadowPass {
   public:
	/** @param settings Atlas sizes; fixed for the pass's lifetime. */
	VKShadowPass(VKContext& context, ResourceManager& resources, const ShadowSettings& settings,
			VKSkinningBlock& skinning);

	/**
	 * Renders every planned view, outside of rendering.
	 * @param castersPerView Shadow-casting draws for each view, aligned with
	 *        plan.views and already culled against each view's frustum.
	 * @param extraCasters Draws further casters (foliage) into each view's
	 *        tile after the mesh casters; may be empty.
	 */
	void execute(VKCommands& commands, const ShadowPlan& plan,
			const std::vector<std::vector<RenderItem>>& castersPerView,
			const std::function<void(size_t)>& extraCasters = nullptr);

	const ShadowSettings& settings() const {
		return m_settings;
	}

   private:
	void drawAtlas(VKCommands& commands, VKImage& atlas, ShadowAtlasKind kind,
			const ShadowPlan& plan, const std::vector<std::vector<RenderItem>>& castersPerView,
			const std::function<void(size_t)>& extraCasters);

	void drawCasters(VKCommands& commands, const std::vector<RenderItem>& casters,
			const Matrix4& viewProjection);

	VKContext& m_context;
	ShadowSettings m_settings;
	VKImage m_directionalAtlas;
	VKImage m_localAtlas;
	VKMeshPrograms m_programs;
	DrawBatches m_batches;
};

/** State shared by everything that draws into a shadow atlas. */
VKRenderState shadowCasterState();

}  // namespace bird::vk

#endif	// BIRD_VK_SHADOW_PASS_H
