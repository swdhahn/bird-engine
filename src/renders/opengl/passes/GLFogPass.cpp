#include "GLFogPass.h"

#include <exception>
#include <string>

#include "../../../diagnostics/Profiler.h"
#include "../../../platform/Log.h"
#include "../../../util/ResourceManager.h"
#include "../GLCapabilities.h"
#include "../GLDrawCommands.h"

namespace bird::gl {

namespace {

template <typename Block>
std::unique_ptr<Buffer<Block>> createBlock(uint32_t binding) {
	return BufferBuilder<Block>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
			.data(std::make_unique<Block[]>(1), 1)
			.bindingPoint(binding)
			.build();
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
	const WorldVector3& drift = m_tracker.advance(environment, frame.deltaSeconds);

	fog::FrameContext context;
	context.renderOrigin = frame.renderOrigin;
	context.hasSky = environment.environmentMap != nullptr;
	context.volumetric = prepareGrid(environment);
	context.drift = drift;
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
	if (m_tracker.isCut(frame)) m_volumetric.discardHistory();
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
