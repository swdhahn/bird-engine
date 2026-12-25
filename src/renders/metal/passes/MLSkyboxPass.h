#ifndef BIRD_ML_SKYBOX_PASS_H
#define BIRD_ML_SKYBOX_PASS_H

#include <memory>

#include "../../generic/EnvironmentMap.h"
#include "../MLRenderEncoder.h"

namespace bird {
class ResourceManager;
}

namespace bird::metal {

/**
 * Renders the active EnvironmentMap's HDR cubemap as an infinitely distant
 * skybox, at depth 1, so only background pixels are shaded. Runs after
 * lighting and before the forward pass, so transparent surfaces and
 * particles blend over the sky.
 */
class MLSkyboxPass {
   public:
	explicit MLSkyboxPass(ResourceManager& resources);

	/** @param encoder The HDR pass. */
	void execute(const EnvironmentMap& environment, MLRenderEncoder& encoder);

   private:
	std::shared_ptr<Shader> m_shader;
};

}  // namespace bird::metal

#endif	// BIRD_ML_SKYBOX_PASS_H
