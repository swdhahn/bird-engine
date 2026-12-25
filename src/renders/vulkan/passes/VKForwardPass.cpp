#include "VKForwardPass.h"

#include "../../../util/ResourceManager.h"
#include "../VKDrawCommands.h"

namespace bird::vk {

VKForwardPass::VKForwardPass(
		VKContext& context, ResourceManager& resources, VKSkinningBlock& skinning)
	: m_programs(resources.loadShader("assets/shaders/mesh.vert", "assets/shaders/forward.frag"),
			  resources.loadShader(
					  "assets/shaders/mesh_instanced.vert", "assets/shaders/forward.frag"),
			  resources.loadShader(
					  "assets/shaders/mesh_skinned.vert", "assets/shaders/forward.frag"),
			  skinning, VKMeshPrograms::SurfaceOverride::Allow),
	  m_particles(context, resources) {}

void VKForwardPass::execute(VKCommands& commands, const RenderQueue& queue,
		const std::vector<ParticleEmitter*>& emitters, const Matrix4& cameraView,
		const WorldVector3& renderOrigin) {
	m_programs.reset();
	VKRenderState state;
	state.depthTest = true;
	state.depthFunc = VKDepthFunc::LessEqual;
	state.depthWrite = true;
	drawItems(commands, queue.bucket(RenderBucket::ForwardOpaque), m_programs, state);
	drawTransparent(commands, queue.bucket(RenderBucket::Transparent));
	m_particles.draw(commands, emitters, cameraView, renderOrigin);
}

void VKForwardPass::drawTransparent(VKCommands& commands, const std::vector<RenderItem>& items) {
	// Blended surfaces test against depth but never write it, so that
	// overlapping transparent layers all remain visible.
	VKRenderState state;
	state.depthTest = true;
	state.depthFunc = VKDepthFunc::LessEqual;
	const Material* bound = nullptr;
	for (const RenderItem& item : items) {
		if (item.material != bound) {
			bindMaterial(commands, *item.material);
			state.cull = materialCull(*item.material);
			state.blend = item.material->getBlendMode() == BlendMode::Additive
								  ? VKBlend::AdditiveAlpha
								  : VKBlend::Alpha;
			state.depthClamp = !item.material->isNearClipped();
			commands.setState(state);
			bound = item.material;
		}
		const VKShader& program = m_programs.prepare(commands, item);
		commands.pushConstants(ObjectPushConstants{item.model});
		drawMesh(commands, program, *item.mesh);
	}
}

}  // namespace bird::vk
