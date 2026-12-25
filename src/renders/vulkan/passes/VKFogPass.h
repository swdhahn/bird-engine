#ifndef BIRD_VK_FOG_PASS_H
#define BIRD_VK_FOG_PASS_H

#include <memory>
#include <vector>

#include "../../generic/FogFrame.h"
#include "../../generic/Shader.h"
#include "../VKVolumetricFog.h"

namespace bird {
class ResourceManager;
}

namespace bird::vk {

/**
 * Owns every fog resource. prepare() binds the settings that forward shaders
 * read and fills the volumetric grid; execute() then fogs what the deferred
 * and skybox passes drew. Later passes fog themselves.
 */
class VKFogPass {
   public:
	VKFogPass(VKContext& context, ResourceManager& resources);

	/**
	 * Call outside of rendering, after shadows, lights and the environment map
	 * are bound.
	 */
	void prepare(VKCommands& commands, const WorldEnvironment& environment,
			const std::vector<LightSnapshot>& lights,
			const std::vector<fog::VolumeSnapshot>& volumes, const FogFrameInfo& frame);

	/** Blends fog over the HDR target. Does nothing while fog is disabled. */
	void execute(VKCommands& commands);

   private:
	VKContext& m_context;
	std::shared_ptr<Shader> m_shader;
	VKVolumetricFog m_volumetric;
	fog::FrameTracker m_tracker;
	bool m_enabled = false;
};

}  // namespace bird::vk

#endif	// BIRD_VK_FOG_PASS_H
