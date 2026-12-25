#include "MLLightingPass.h"

#include "../../../util/ResourceManager.h"
#include "../../generic/PrimitiveMeshes.h"

namespace bird::metal {

MLLightingPass::MLLightingPass(ResourceManager& resources)
	: m_directionalShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/light_directional.frag")),
	  m_volumeShader(resources.loadShader(
			  "assets/shaders/light_volume.vert", "assets/shaders/light_volume.frag")),
	  m_sphere(buildPositionMesh(generateLightSphere(16, 12))),
	  m_cone(buildPositionMesh(generateLightCone(24))) {}

void MLLightingPass::execute(const std::vector<LightSnapshot>& lights, const Frustum& frustum,
		MLRenderEncoder& encoder) {
	encoder.setBlend(MLBlend::Additive);
	encoder.setCull(MLCull::None);

	// Ambient and directional lights touch every covered pixel.
	encoder.disableDepth();
	encoder.setProgram(native(*m_directionalShader));
	encoder.drawFullscreenQuad();

	MLShader& volumeShader = native(*m_volumeShader);
	encoder.setProgram(volumeShader);
	encoder.setDepth(MLDepthFunc::Greater, false);
	encoder.setDepthClamp(true);  // far faces beyond the far plane still draw
	for (const LightSnapshot& light : lights) {
		if (light.type == LightType::Directional || light.intensity <= 0.0f) continue;
		if (!frustum.intersectsSphere(light.position, light.range)) continue;
		const LightVolumePushConstants push{lightVolumeTransform(light), toGpuLight(light)};
		volumeShader.setPushConstants(&push, sizeof(push));
		encoder.draw(native(light.type == LightType::Spot ? *m_cone : *m_sphere));
	}
	encoder.setDepthClamp(false);
}

}  // namespace bird::metal
