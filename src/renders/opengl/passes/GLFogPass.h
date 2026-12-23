#ifndef BIRD_GL_FOG_PASS_H
#define BIRD_GL_FOG_PASS_H

#include <memory>
#include <vector>

#include "../../generic/Buffer.h"
#include "../../generic/Fog.h"
#include "../GLRenderState.h"
#include "../GLRenderTargets.h"
#include "../GLVolumetricFog.h"

namespace bird::gl {

/** Camera state fog needs for one frame. */
struct FogFrameInfo {
	Matrix4 viewProjection{1.0f};
	/** Relative to renderOrigin, like every coordinate here. */
	Vector3 cameraPosition{0.0f};
	WorldVector3 renderOrigin{0.0};
	Frustum frustum;
	float deltaSeconds = 0.0f;
	/** Identifies the camera; a change discards the fog's history. */
	const void* camera = nullptr;
};

/**
 * Owns every fog resource. prepare() uploads the settings that forward
 * shaders read and fills the volumetric grid; execute() then fogs what the
 * deferred and skybox passes drew. Later passes fog themselves.
 */
class GLFogPass {
   public:
	explicit GLFogPass(ResourceManager& resources);

	/** Call after shadows, lights and the environment map are bound. */
	void prepare(const WorldEnvironment& environment, const std::vector<LightSnapshot>& lights,
			const std::vector<fog::VolumeSnapshot>& volumes, const FogFrameInfo& frame,
			GLRenderState& state);

	/** Blends fog over the HDR target. Does nothing while fog is disabled. */
	void execute(GLRenderTargets& targets, GLRenderState& state);

   private:
	/** Fits the grid to the settings. @return False when fog must do without. */
	bool prepareGrid(const WorldEnvironment& environment);

	std::shared_ptr<Shader> m_shader;
	GLVolumetricFog m_volumetric;
	std::unique_ptr<Buffer<FogUBOData>> m_block;
	std::unique_ptr<Buffer<FogVolumesUBOData>> m_volumesBlock;
	WorldVector3 m_drift{0.0};
	const void* m_camera = nullptr;
	WorldVector3 m_cameraPosition{0.0};
	bool m_enabled = false;
	/** The grid could not be created; not tried again. */
	bool m_gridFailed = false;
};

}  // namespace bird::gl

#endif	// BIRD_GL_FOG_PASS_H
