#include "VKSkyboxPass.h"

#include "../../../util/ResourceManager.h"
#include "../VKDrawCommands.h"
#include "../VKIBLEnvironment.h"

namespace bird::vk {

VKSkyboxPass::VKSkyboxPass(ResourceManager& resources)
	: m_shader(resources.loadShader("assets/shaders/skybox.vert", "assets/shaders/skybox.frag")) {}

void VKSkyboxPass::execute(VKCommands& commands, const EnvironmentMap& environment) {
	VKRenderState state;
	state.depthTest = true;
	state.depthFunc = VKDepthFunc::LessEqual;
	commands.setState(state);
	const auto& program = static_cast<const VKShader&>(*m_shader);
	commands.bindProgram(program);
	commands.bindTexture(0, static_cast<const VKIBLEnvironment&>(environment).sky());
	drawMesh(commands, program, VKIBLEnvironment::skyCube());
}

}  // namespace bird::vk
