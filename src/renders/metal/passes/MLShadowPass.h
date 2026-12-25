#ifndef BIRD_ML_SHADOW_PASS_H
#define BIRD_ML_SHADOW_PASS_H

#include <functional>
#include <memory>
#include <vector>

#include "../../generic/Buffer.h"
#include "../../generic/RenderQueue.h"
#include "../../generic/ShadowPlanner.h"
#include "../MLRenderEncoder.h"
#include "../MLSkinning.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

/**
 * Renders shadow-caster depth into the directional and local atlases, and
 * publishes the shadow uniform block (binding 3) and atlas samplers (slots 8
 * and 9) for the lighting and forward passes.
 */
class MLShadowPass {
   public:
	/** Draws further casters into a view's tile, given its index in the plan. */
	using ExtraCasters = std::function<void(size_t view, MLRenderEncoder& encoder)>;

	/**
	 * Allocates the atlases and loads the caster programs.
	 * @param settings Atlas sizes; fixed for the pass's lifetime.
	 */
	MLShadowPass(ResourceManager& resources, const ShadowSettings& settings,
			MLSkinningBlock& skinning);

	/**
	 * Uploads the plan's GPU block and renders every planned view, one
	 * render pass per atlas.
	 * @param castersPerView Draws for each view, aligned with plan.views and
	 *        already culled against each view's frustum.
	 * @param extraCasters Runs after a view's mesh casters; may be empty.
	 */
	void execute(const ShadowPlan& plan, const std::vector<std::vector<RenderItem>>& castersPerView,
			const ExtraCasters& extraCasters = nullptr);

	/** Binds the shadow block and both atlases for sampling. */
	void bindForSampling();

	const ShadowSettings& settings() const { return m_settings; }

   private:
	void renderAtlas(ShadowAtlasKind atlas, const ShadowPlan& plan,
			const std::vector<std::vector<RenderItem>>& castersPerView,
			const ExtraCasters& extraCasters);

	ShadowSettings m_settings;
	std::shared_ptr<Texture> m_directionalDepth;
	std::shared_ptr<Texture> m_localDepth;
	MLMeshPrograms m_programs;
	std::unique_ptr<Buffer<ShadowUBOData>> m_shadowBlock;
};

}  // namespace bird::metal

#endif	// BIRD_ML_SHADOW_PASS_H
