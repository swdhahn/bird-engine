#ifndef BIRD_VK_IBL_ENVIRONMENT_H
#define BIRD_VK_IBL_ENVIRONMENT_H

#include <memory>

#include "../generic/EnvironmentImage.h"
#include "../generic/EnvironmentMap.h"
#include "VKContext.h"

namespace bird {
class Mesh;
}

namespace bird::vk {

/**
 * An environment's cubemaps (RGBA16F): the sky, diffuse irradiance, and
 * specular reflections with one mip level per roughness. Baking records
 * commands and returns; the GPU does the work with the next frame.
 */
class VKIBLEnvironment : public EnvironmentMap {
   public:
	static std::shared_ptr<VKIBLEnvironment> createProcedural(
			const SkyboxProceduralParams& params, const IBLQualitySettings& quality);
	static std::shared_ptr<VKIBLEnvironment> createFromEquirectangular(
			const EnvironmentImage& image, const IBLQualitySettings& quality);
	static std::shared_ptr<VKIBLEnvironment> createFromCubemap(
			const EnvironmentImage& image, const IBLQualitySettings& quality);

	VKSampledImage sky() const {
		return m_sky->sampled();
	}
	/**
	 * Binds what surfaces reflect: irradiance (10), reflections (11) and the
	 * BRDF lookup table (12); black when there is no environment.
	 */
	static void bindForSampling(VKCommands& commands, const EnvironmentMap* environment);

	/** Cube the sky is drawn on. */
	static const Mesh& skyCube();
	/** Frees what all environments share. Call before the context goes. */
	static void releaseSharedResources();

   private:
	/** Bakes the lighting of a sky whose mip levels are filled. */
	VKIBLEnvironment(std::unique_ptr<VKImage> sky, const IBLQualitySettings& quality);

	std::unique_ptr<VKImage> m_sky;
	std::unique_ptr<VKImage> m_irradiance;
	std::unique_ptr<VKImage> m_reflections;
};

}  // namespace bird::vk

#endif	// BIRD_VK_IBL_ENVIRONMENT_H
