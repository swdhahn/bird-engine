#ifndef BIRD_VK_LIGHTING_PASS_H
#define BIRD_VK_LIGHTING_PASS_H

#include <memory>
#include <vector>

#include "../../generic/LightList.h"
#include "../VKCommands.h"

namespace bird {
class Mesh;
class ResourceManager;
class Shader;
}  // namespace bird

namespace bird::vk {

/**
 * Adds light to the HDR image from the G-buffer:
 *   1. one fullscreen draw for ambient plus every directional light;
 *   2. one rasterized volume per point (sphere) or spot (cone) light,
 *      covering only the pixels the light can reach.
 * Volumes draw both faces with depth test GREATER and depth clamping, so
 * only surfaces inside the volume pass, including when the camera sits
 * inside the volume. Expects the G-buffer, lights and shadows to be bound.
 */
class VKLightingPass {
   public:
	explicit VKLightingPass(ResourceManager& resources);

	/** Draws while rendering to VKRenderTargets::hdrPass(). */
	void execute(VKCommands& commands, const std::vector<LightSnapshot>& lights,
			const Frustum& frustum);

   private:
	std::shared_ptr<Shader> m_directionalShader;
	std::shared_ptr<Shader> m_volumeShader;
	std::shared_ptr<Mesh> m_sphere;
	std::shared_ptr<Mesh> m_cone;
};

}  // namespace bird::vk

#endif	// BIRD_VK_LIGHTING_PASS_H
