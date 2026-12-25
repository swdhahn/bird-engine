#include "VKLightingPass.h"

#include "../../../util/ResourceManager.h"
#include "../../generic/PrimitiveMeshes.h"
#include "../VKDrawCommands.h"

namespace bird::vk {

VKLightingPass::VKLightingPass(ResourceManager& resources)
	: m_directionalShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/light_directional.frag")),
	  m_volumeShader(resources.loadShader(
			  "assets/shaders/light_volume.vert", "assets/shaders/light_volume.frag")),
	  m_sphere(buildPositionMesh(generateLightSphere(16, 12))),
	  m_cone(buildPositionMesh(generateLightCone(24))) {}

void VKLightingPass::execute(VKCommands& commands, const std::vector<LightSnapshot>& lights,
		const Frustum& frustum) {
	// Ambient and directional lights touch every covered pixel.
	VKRenderState state;
	state.blend = VKBlend::Additive;
	commands.setState(state);
	const auto& directional = static_cast<const VKShader&>(*m_directionalShader);
	commands.bindProgram(directional);
	drawFullscreenQuad(commands, directional);

	state.depthTest = true;
	state.depthFunc = VKDepthFunc::Greater;
	state.depthClamp = true;  // far faces beyond the far plane still draw
	commands.setState(state);
	const auto& volume = static_cast<const VKShader&>(*m_volumeShader);
	commands.bindProgram(volume);
	for (const LightSnapshot& light : lights) {
		if (light.type == LightType::Directional || light.intensity <= 0.0f) continue;
		if (!frustum.intersectsSphere(light.position, light.range)) continue;
		commands.pushConstants(
				LightVolumePushConstants{lightVolumeTransform(light), toGpuLight(light)});
		drawMesh(commands, volume, light.type == LightType::Spot ? *m_cone : *m_sphere);
	}
}

}  // namespace bird::vk
