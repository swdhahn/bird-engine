#ifndef BIRD_VK_POST_PROCESS_PASS_H
#define BIRD_VK_POST_PROCESS_PASS_H

#include <memory>

#include "../VKRenderTargets.h"

namespace bird {
class ResourceManager;
class Shader;
}  // namespace bird

namespace bird::vk {

/** Turns the HDR image into the picture shown in the window. */
class VKPostProcessPass {
   public:
	explicit VKPostProcessPass(ResourceManager& resources);

	/** Exposure and tone mapping into the LDR image, outside of rendering. */
	void tonemap(VKCommands& commands, VKRenderTargets& targets);
	/**
	 * FXAA into the window's image, which is being rendered to. Averages down
	 * or stretches up when the targets differ from it in size.
	 */
	void resolve(VKCommands& commands, VKRenderTargets& targets);

   private:
	std::shared_ptr<Shader> m_tonemapShader;
	std::shared_ptr<Shader> m_fxaaShader;
};

}  // namespace bird::vk

#endif	// BIRD_VK_POST_PROCESS_PASS_H
