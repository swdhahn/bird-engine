#ifndef BIRD_ML_LIGHTING_PASS_H
#define BIRD_ML_LIGHTING_PASS_H

#include <memory>
#include <vector>

#include "../../generic/LightList.h"
#include "../MLRenderEncoder.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

/**
 * Accumulates lighting into the HDR target from the G-buffer:
 *   1. one fullscreen draw for ambient plus every directional light;
 *   2. one rasterized volume per point (sphere) or spot (cone) light,
 *      covering only the pixels the light can reach.
 * Volumes draw both faces with depth test GREATER and depth clamping, so
 * only surfaces inside the volume pass, also when the camera sits inside it.
 * Expects the shadow and light blocks, the atlases and the G-buffer bound.
 */
class MLLightingPass {
   public:
	explicit MLLightingPass(ResourceManager& resources);

	/**
	 * @param lights Frame lights, with shadow indices already assigned.
	 * @param frustum Camera frustum for culling volumes.
	 * @param encoder The HDR pass.
	 */
	void execute(const std::vector<LightSnapshot>& lights, const Frustum& frustum,
			MLRenderEncoder& encoder);

   private:
	std::shared_ptr<Shader> m_directionalShader;
	std::shared_ptr<Shader> m_volumeShader;
	std::shared_ptr<Mesh> m_sphere;
	std::shared_ptr<Mesh> m_cone;
};

}  // namespace bird::metal

#endif	// BIRD_ML_LIGHTING_PASS_H
