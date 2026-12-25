#include "VKFogPass.h"

#include "../../../diagnostics/Profiler.h"
#include "../../../scene/Camera.h"
#include "../../../util/ResourceManager.h"
#include "../VKContext.h"
#include "../VKDrawCommands.h"

namespace bird::vk {

VKFogPass::VKFogPass(VKContext& context, ResourceManager& resources)
	: m_context(context),
	  m_shader(resources.loadShader("assets/shaders/passthrough.vert", "assets/shaders/fog.frag")),
	  m_volumetric(context) {}

void VKFogPass::prepare(VKCommands& commands, const WorldEnvironment& environment,
		const std::vector<LightSnapshot>& lights, const std::vector<fog::VolumeSnapshot>& volumes,
		const FogFrameInfo& frame) {
	m_enabled = fog::isDrawn(environment);
	if (!m_enabled) {
		m_volumetric.discardHistory();
		return;	 // a block left unbound is zero, which means no fog
	}
	PROFILE_SCOPE("Fog");
	fog::FrameContext context;
	context.renderOrigin = frame.renderOrigin;
	context.hasSky = environment.environmentMap != nullptr;
	context.volumetric = fog::wantsVolumetric(environment, true, false);
	context.drift = m_tracker.advance(environment, frame.deltaSeconds);
	const FogUBOData block = fog::resolve(environment, lights, context);
	VKFrameMemory& memory = m_context.frames().memory();
	commands.bindBlock(UBO_BINDING_FOG, memory.uniform(&block, sizeof(block)));
	if (!context.volumetric) {
		m_volumetric.discardHistory();
		return;
	}

	const FogVolumesUBOData local =
			fog::buildVolumesBlock(volumes, frame.cameraPosition, frame.frustum, block.grid.x);
	commands.bindBlock(UBO_BINDING_FOG_VOLUMES, memory.uniform(&local, sizeof(local)));
	if (m_tracker.isCut(frame)) m_volumetric.discardHistory();
	m_volumetric.resize(fog::gridSize(environment.volumetricFogQuality));
	m_volumetric.fill(commands, frame.viewProjection, frame.renderOrigin, block.grid.x);
}

void VKFogPass::execute(VKCommands& commands) {
	if (!m_enabled) return;
	VKRenderState state;
	state.blend = VKBlend::Fog;
	commands.setState(state);
	const auto& program = static_cast<const VKShader&>(*m_shader);
	commands.bindProgram(program);
	drawFullscreenQuad(commands, program);
}

}  // namespace bird::vk
