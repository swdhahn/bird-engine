#ifndef BIRD_VK_PIPELINE_H
#define BIRD_VK_PIPELINE_H

#include <memory>
#include <string>

#include "../GraphicsPipeline.h"
#include "VKContext.h"
#include "VKDebugRenderer.h"
#include "VKFoliageRenderer.h"
#include "VKSwapChain.h"
#include "VKRenderTargets.h"
#include "VKUIRenderer.h"
#include "passes/VKFogPass.h"
#include "passes/VKForwardPass.h"
#include "passes/VKGBufferPass.h"
#include "passes/VKLightingPass.h"
#include "passes/VKPostProcessPass.h"
#include "passes/VKShadowPass.h"
#include "passes/VKSkyboxPass.h"

namespace bird::vk {

/**
 * Vulkan 1.2 renderer. Draws the same frame as gl::GLPipeline, in as few
 * passes as the order allows, for GPUs that render in tiles:
 *
 *  0. Compute:  culls foliage for every view; fills the fog grid after 1.
 *  1. Shadows:  one pass per atlas.
 *  2. G-buffer: opaque and masked lit surfaces; emissive seeds HDR.
 *  3. HDR:      lighting, sky, fog, forward surfaces, particles, debug lines.
 *               Depth is tested and sampled, not copied. A second pass
 *               follows the sky when something must write depth.
 *  4. Tone mapping, submitted without waiting for the window.
 *  5. Window:   FXAA, then the UI.
 */
class VKPipeline : public GraphicsPipeline {
   public:
	VKPipeline();
	~VKPipeline() override;

	void init() override;
	void cleanUp() override;
	void renderRootScene(Scene* scene) override;
	void present() override;
	std::string getName() const override;

   protected:
	void onFoliageSystemRemoved(FoliageSystem* foliage) override;

   private:
	/** Recreates the world's targets when another size is asked for. */
	void updateRenderTargets();
	/** Draws steps 1 to 4 for the active camera. */
	void renderWorld();
	/** Draws step 3. */
	void renderHdr(VKCommands& commands, const WorldFrame& frame);
	void renderDebugLines(VKCommands& commands);
	/** Draws the finished world and the UI into the window's next image. */
	void renderWindow();
	void renderUI(VKCommands& commands);
	/** Writes the window's image when FrameCapture asks for it. */
	void captureFrameIfRequested();

	std::unique_ptr<VKContext> m_context;
	std::unique_ptr<VKSwapChain> m_swapChain;
	/** The window's image being drawn, or nullptr while it shows none. */
	VKImage* m_windowImage = nullptr;
	/** An earlier submission of the frame waited for the window's image. */
	bool m_imageAwaited = false;
	std::shared_ptr<Shader> m_uiShader;
	std::shared_ptr<Shader> m_debugLineShader;
	std::unique_ptr<VKRenderTargets> m_targets;
	/** Declared before the passes that reference it (destroyed after). */
	VKSkinningBlock m_skinning;
	std::unique_ptr<VKShadowPass> m_shadowPass;
	std::unique_ptr<VKGBufferPass> m_gBufferPass;
	std::unique_ptr<VKLightingPass> m_lightingPass;
	std::unique_ptr<VKSkyboxPass> m_skyboxPass;
	std::unique_ptr<VKFogPass> m_fogPass;
	std::unique_ptr<VKForwardPass> m_forwardPass;
	std::unique_ptr<VKPostProcessPass> m_postProcessPass;
	std::unique_ptr<VKFoliageRenderer> m_foliage;
	std::unique_ptr<VKDebugRenderer> m_debugRenderer;
	VKUIRenderer m_uiRenderer;
};

}  // namespace bird::vk

#endif	// BIRD_VK_PIPELINE_H
