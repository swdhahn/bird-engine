#include "MLSkyboxPass.h"

#include "../../../util/ResourceManager.h"
#include "../MLIBLEnvironment.h"

namespace bird::metal {

MLSkyboxPass::MLSkyboxPass(ResourceManager& resources)
	: m_shader(resources.loadShader("assets/shaders/skybox.vert", "assets/shaders/skybox.frag")) {}

void MLSkyboxPass::execute(const EnvironmentMap& environment, MLRenderEncoder& encoder) {
	encoder.setDepth(MLDepthFunc::LessEqual, false);
	encoder.setBlend(MLBlend::None);
	encoder.setCull(MLCull::None);
	encoder.setProgram(native(*m_shader));
	bindTexture(0, MLTextureKind::Cube,
			static_cast<const MLIBLEnvironment&>(environment).environmentCubemap());
	MLIBLEnvironment::drawUnitCube(encoder);
}

}  // namespace bird::metal
