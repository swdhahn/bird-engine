#ifndef BIRD_ML_PIPELINE_H
#define BIRD_ML_PIPELINE_H

#include <memory>
#include <string>

#include "../GraphicsPipeline.h"
#include "MLDebugRenderer.h"
#include "MLFoliageRenderer.h"
#include "MLRenderTargets.h"
#include "MLSkinning.h"
#include "MLSwapChain.h"
#include "MLUIRenderer.h"
#include "passes/MLFogPass.h"
#include "passes/MLForwardPass.h"
#include "passes/MLGBufferPass.h"
#include "passes/MLLightingPass.h"
#include "passes/MLPostProcessPass.h"
#include "passes/MLShadowPass.h"
#include "passes/MLSkyboxPass.h"

namespace bird::metal {

/**
 * Metal graphics pipeline for Apple GPUs: the frame of gl::GLPipeline,
 * arranged for a tile-based GPU, which pays for every render pass by moving
 * its targets between tile and main memory.
 *
 * Frame sequence:
 *  1. Foliage:  uploads, impostors, trample map, and culling of every view.
 *  2. Shadow:   one render pass per atlas.
 *  3. Fog:      volumetric grid.
 *  4. G-buffer: opaque and masked lit surfaces; emissive seeds HDR.
 *  5. Depth copy, so the next pass can test against depth and sample it.
 *  6. HDR:      lighting, skybox, fog, forward and debug lines, in one pass.
 *  7. Tone mapping into LDR.
 *  8. Window:   FXAA, then UI, in one pass.
 */
class MLPipeline : public GraphicsPipeline {
   public:
	MLPipeline();
	~MLPipeline() override;

	/** Creates the window, its swap chain, shaders and render targets. */
	void init() override;
	void cleanUp() override;
	void renderRootScene(Scene* scene) override;
	void present() override;
	std::string getName() const override;

   protected:
	void onFoliageSystemRemoved(FoliageSystem* foliage) override;

   private:
	/** Records steps 1 to 7 for the active camera. */
	void renderWorld();
	/** Records step 8, then submits the frame. */
	void renderWindow();
	/** Draws the UI over the window image. */
	void renderUI(MLRenderEncoder& encoder);

	/**
	 * Recreates the world's targets when the window size or the active
	 * camera's WorldEnvironment::renderScale or renderHeight asks for
	 * another size.
	 */
	void updateRenderTargets();

	std::unique_ptr<MLSwapChain> m_swapChain;
	std::unique_ptr<MLRenderTargets> m_targets;
	std::unique_ptr<Buffer<LightsUBOData>> m_lightsBlock;
	/** Declared before the passes that reference it (destroyed after). */
	std::unique_ptr<MLSkinningBlock> m_skinning;
	std::unique_ptr<MLShadowPass> m_shadowPass;
	std::unique_ptr<MLFoliageRenderer> m_foliage;
	std::unique_ptr<MLGBufferPass> m_gBufferPass;
	std::unique_ptr<MLLightingPass> m_lightingPass;
	std::unique_ptr<MLSkyboxPass> m_skyboxPass;
	std::unique_ptr<MLFogPass> m_fogPass;
	std::unique_ptr<MLForwardPass> m_forwardPass;
	std::unique_ptr<MLPostProcessPass> m_postProcessPass;
	std::unique_ptr<MLUIRenderer> m_uiRenderer;
	std::unique_ptr<MLDebugRenderer> m_debugRenderer;
	uint64_t m_frameIndex = 0;
};

}  // namespace bird::metal

#endif	// BIRD_ML_PIPELINE_H
