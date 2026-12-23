#include "GLFogPass.h"

#include <cmath>
#include <exception>
#include <string>

#include "../../../diagnostics/Profiler.h"
#include "../../../platform/Log.h"
#include "../../../util/ResourceManager.h"
#include "../GLCapabilities.h"
#include "../GLDrawCommands.h"

namespace bird::gl {

namespace {

/** Speed of the density pattern in a wind of strength 1, in m/s. */
constexpr double kDriftSpeed = 2.0;
/** Moving farther than this between frames counts as a cut to another view. */
constexpr double kCutDistance = 20.0;

template <typename Block>
std::unique_ptr<Buffer<Block>> createBlock(uint32_t binding) {
	return BufferBuilder<Block>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
			.data(std::make_unique<Block[]>(1), 1)
			.bindingPoint(binding)
			.build();
}

/** How far the pattern moves in a frame. */
WorldVector3 driftStep(const WorldEnvironment& environment, float seconds) {
	const WorldVector3 wind(environment.windDirection.x, 0.0, environment.windDirection.z);
	const double length = glm::length(wind);
	const double step = kDriftSpeed * environment.windStrength * seconds;
	if (!std::isfinite(length) || length < 1.0e-5 || !std::isfinite(step)) return WorldVector3(0.0);
	return wind * (step / length);
}

}  // namespace

GLFogPass::GLFogPass(ResourceManager& resources)
	: m_shader(resources.loadShader("assets/shaders/passthrough.vert", "assets/shaders/fog.frag")),
	  m_volumetric(resources),
	  m_block(createBlock<FogUBOData>(UBO_BINDING_FOG)),
	  m_volumesBlock(createBlock<FogVolumesUBOData>(UBO_BINDING_FOG_VOLUMES)) {}

bool GLFogPass::prepareGrid(const WorldEnvironment& environment) {
	const GLCapabilities& caps = GLCapabilities::current();
	if (m_gridFailed || !fog::wantsVolumetric(environment, caps.volumetricFog, caps.isEmbedded())) {
		return false;
	}
	try {
		m_volumetric.resize(fog::gridSize(environment.volumetricFogQuality));
	} catch (const std::exception& error) {
		m_gridFailed = true;
		platform::log(platform::LogLevel::Warning,
				std::string("Volumetric fog is unavailable, simple fog replaces it: ") +
						error.what());
	}
	return !m_gridFailed;
}

void GLFogPass::prepare(const WorldEnvironment& environment,
		const std::vector<LightSnapshot>& lights, const std::vector<fog::VolumeSnapshot>& volumes,
		const FogFrameInfo& frame, GLRenderState& state) {
	m_volumetric.bindForSampling();
	m_block->bindToBindingPoint();
	const bool enabled = fog::isDrawn(environment);
	if (!enabled && !m_enabled) return;	 // the block already says so
	PROFILE_SCOPE("Fog");
	m_enabled = enabled;
	m_drift += driftStep(environment, frame.deltaSeconds);

	fog::FrameContext context;
	context.renderOrigin = frame.renderOrigin;
	context.hasSky = environment.environmentMap != nullptr;
	context.volumetric = prepareGrid(environment);
	context.drift = m_drift;
	FogUBOData block = fog::resolve(environment, lights, context);
	m_block->update(&block, 1, 0);
	if (!context.volumetric) {
		m_volumetric.discardHistory();
		return;
	}

	FogVolumesUBOData local =
			fog::buildVolumesBlock(volumes, frame.cameraPosition, frame.frustum, block.grid.x);
	m_volumesBlock->update(&local, 1, 0);
	m_volumesBlock->bindToBindingPoint();
	const WorldVector3 position = frame.renderOrigin + WorldVector3(frame.cameraPosition);
	if (frame.camera != m_camera || glm::length(position - m_cameraPosition) > kCutDistance) {
		m_volumetric.discardHistory();
	}
	m_camera = frame.camera;
	m_cameraPosition = position;
	m_volumetric.fill(frame.viewProjection, frame.renderOrigin, block.grid.x, state);
	m_volumetric.bindForSampling();
}

void GLFogPass::execute(GLRenderTargets& targets, GLRenderState& state) {
	if (!m_enabled) return;
	targets.hdr().bindForDrawing();
	state.setDepthTest(false);
	state.setDepthWrite(false);
	state.setBlend(GLBlend::Fog);
	state.setCull(GLCull::None);
	static_cast<GLShader&>(*m_shader).bind();
	bindTextureUnit(SAMPLER_BINDING_GBUFFER_DEPTH, targets.depth());
	drawFullscreenQuad();
	state.setBlend(GLBlend::None);
	state.setDepthWrite(true);
}

}  // namespace bird::gl
