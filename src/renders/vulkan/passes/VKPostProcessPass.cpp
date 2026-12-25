#include "VKPostProcessPass.h"

#include "../../../util/ResourceManager.h"
#include "../VKDrawCommands.h"

namespace bird::vk {

VKPostProcessPass::VKPostProcessPass(ResourceManager& resources)
	: m_tonemapShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/tonemap.frag")),
	  m_fxaaShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/fxaa.frag")) {}

void VKPostProcessPass::tonemap(VKCommands& commands, VKRenderTargets& targets) {
	commands.transition(
			{{&targets.hdr(), VKUse::Sampled}, {&targets.depth(), VKUse::Sampled}});
	VKRenderPass pass;
	pass.colors.resize(1);
	pass.colors[0].image = &targets.ldr();
	pass.colors[0].discard = true;
	commands.beginRendering(pass);
	commands.setState({});
	const auto& program = static_cast<const VKShader&>(*m_tonemapShader);
	commands.bindProgram(program);
	commands.bindTexture(0, targets.hdr().sampled());
	drawFullscreenQuad(commands, program);
	commands.endRendering();
	commands.transition(targets.ldr(), VKUse::Sampled);
}

void VKPostProcessPass::resolve(VKCommands& commands, VKRenderTargets& targets) {
	commands.setState({});
	const auto& program = static_cast<const VKShader&>(*m_fxaaShader);
	commands.bindProgram(program);
	commands.bindTexture(0, targets.ldr().sampled());
	drawFullscreenQuad(commands, program);
}

}  // namespace bird::vk
