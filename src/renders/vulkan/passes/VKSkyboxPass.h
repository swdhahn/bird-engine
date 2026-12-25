#ifndef BIRD_VK_SKYBOX_PASS_H
#define BIRD_VK_SKYBOX_PASS_H

#include <memory>

#include "../VKCommands.h"

namespace bird {
class EnvironmentMap;
class ResourceManager;
class Shader;
}  // namespace bird

namespace bird::vk {

/** Draws an environment map wherever no surface was drawn. */
class VKSkyboxPass {
   public:
	explicit VKSkyboxPass(ResourceManager& resources);

	/** Draws while rendering to VKRenderTargets::hdrPass(). */
	void execute(VKCommands& commands, const EnvironmentMap& environment);

   private:
	std::shared_ptr<Shader> m_shader;
};

}  // namespace bird::vk

#endif	// BIRD_VK_SKYBOX_PASS_H
