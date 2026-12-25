#ifndef BIRD_ML_POST_PROCESS_PASS_H
#define BIRD_ML_POST_PROCESS_PASS_H

#include <memory>

#include "../MLRenderEncoder.h"
#include "../MLRenderTargets.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

/**
 * Resolves HDR to the screen: exposure and ACES tone mapping (or a G-buffer
 * debug view) into the LDR target, then FXAA into the window's image.
 */
class MLPostProcessPass {
   public:
	explicit MLPostProcessPass(ResourceManager& resources);

	/** Fills the LDR target in a render pass of its own. */
	void toneMap(const MLRenderTargets& targets);

	/** Draws the LDR target over the whole window image, upright. */
	void present(const MLRenderTargets& targets, MLRenderEncoder& encoder);

   private:
	std::shared_ptr<Shader> m_tonemapShader;
	std::shared_ptr<Shader> m_fxaaShader;
	/**
	 * The full-screen quad upside down. Rendering keeps row 0 at the bottom,
	 * as OpenGL does, but a window shows row 0 at the top.
	 */
	std::shared_ptr<Mesh> m_presentQuad;
};

}  // namespace bird::metal

#endif	// BIRD_ML_POST_PROCESS_PASS_H
