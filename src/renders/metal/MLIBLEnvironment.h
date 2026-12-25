#ifndef BIRD_ML_IBL_ENVIRONMENT_H
#define BIRD_ML_IBL_ENVIRONMENT_H

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "../generic/EnvironmentMap.h"
#include "MLBindings.h"

namespace bird::metal {

class MLRenderEncoder;

/**
 * Environment cubemap with its diffuse irradiance and specular prefilter
 * maps, baked on the GPU. The BRDF lookup table is shared by all of them.
 * See EnvironmentMap for the create functions.
 */
class MLIBLEnvironment : public EnvironmentMap {
   public:
	static std::shared_ptr<MLIBLEnvironment> createProcedural(
			const SkyboxProceduralParams& params, const IBLQualitySettings& quality);
	static std::shared_ptr<MLIBLEnvironment> createFromEquirectangular(
			const std::string& path, const IBLQualitySettings& quality);
	static std::shared_ptr<MLIBLEnvironment> createFromEquirectangularPixels(const float* pixels,
			uint32_t width, uint32_t height, uint32_t channels, const IBLQualitySettings& quality);
	static std::shared_ptr<MLIBLEnvironment> createFromCubemapFaces(
			const std::array<std::string, 6>& facePaths, const IBLQualitySettings& quality);

	const MLTextureBinding& environmentCubemap() const { return m_environment; }

	/**
	 * Binds the irradiance map, the prefilter map and the BRDF table (slots
	 * 10 to 12), or nothing but black for nullptr.
	 */
	static void bindForSampling(const EnvironmentMap* environment);

	/** Draws the cube [-1, 1]^3 from position-only vertices. */
	static void drawUnitCube(MLRenderEncoder& encoder);

	/** Frees the BRDF table and the cube. */
	static void releaseSharedResources();

   private:
	MLIBLEnvironment(const MLTextureBinding& environment, const MLTextureBinding& irradiance,
			const MLTextureBinding& prefilter, const IBLQualitySettings& quality);

	/** Computes both maps from level 0 of a cubemap. */
	static std::shared_ptr<MLIBLEnvironment> bake(
			const MLTextureBinding& environment, const IBLQualitySettings& quality);

	MLTextureBinding m_environment;
	MLTextureBinding m_irradiance;
	MLTextureBinding m_prefilter;
};

}  // namespace bird::metal

#endif	// BIRD_ML_IBL_ENVIRONMENT_H
