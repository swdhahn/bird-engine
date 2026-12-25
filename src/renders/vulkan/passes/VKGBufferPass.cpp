#include "VKGBufferPass.h"

#include "../../../util/ResourceManager.h"
#include "../VKDrawCommands.h"

namespace bird::vk {

VKRenderState gBufferState() {
	VKRenderState state;
	state.depthTest = true;
	state.depthWrite = true;
	return state;
}

VKGBufferPass::VKGBufferPass(ResourceManager& resources, VKSkinningBlock& skinning)
	: m_programs(resources.loadShader("assets/shaders/mesh.vert", "assets/shaders/gbuffer.frag"),
			  resources.loadShader(
					  "assets/shaders/mesh_instanced.vert", "assets/shaders/gbuffer.frag"),
			  resources.loadShader(
					  "assets/shaders/mesh_skinned.vert", "assets/shaders/gbuffer.frag"),
			  skinning, VKMeshPrograms::SurfaceOverride::Allow) {}

void VKGBufferPass::execute(VKCommands& commands, const std::vector<RenderItem>& items,
		VKRenderTargets& targets, const Vector3& clearColor,
		const std::function<void()>& extraDraws) {
	VKRenderPass pass;
	for (VKImage* image :
			{&targets.albedoOcclusion(), &targets.normalRoughnessMetallic(), &targets.hdr()}) {
		VKTarget target;
		target.image = image;
		target.clear = true;
		pass.colors.push_back(target);
	}
	pass.colors.back().clearValue.color = {{clearColor.x, clearColor.y, clearColor.z, 1.0f}};
	pass.depth.image = &targets.depth();
	pass.depth.clear = true;
	pass.depth.clearValue.depthStencil = {1.0f, 0};
	commands.beginRendering(pass);
	m_programs.reset();
	drawItems(commands, items, m_programs, gBufferState());
	if (extraDraws) extraDraws();
	commands.endRendering();
}

}  // namespace bird::vk
