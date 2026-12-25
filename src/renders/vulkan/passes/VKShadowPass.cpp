#include "VKShadowPass.h"

#include <algorithm>

#include "../../../util/ResourceManager.h"
#include "../VKDrawCommands.h"

namespace bird::vk {

namespace {

/** Depth offsets that keep surfaces from shadowing themselves. */
constexpr float kConstantBias = 4.0f;
constexpr float kSlopeBias = 2.0f;

VKImageDescription atlasDescription(VKContext& context, uint32_t size) {
	VKSampling sampling;
	sampling.clampToEdge = true;
	sampling.depthCompare = true;
	VKImageDescription description;
	description.format = VK_FORMAT_D32_SFLOAT;
	description.extent = {size, size, 1};
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	description.sampler = context.samplers().get(sampling);
	return description;
}

}  // namespace

VKRenderState shadowCasterState() {
	VKRenderState state;
	state.depthTest = true;
	state.depthWrite = true;
	state.depthClamp = true;  // casters behind the near plane still occlude
	state.depthBias = true;
	return state;
}

VKShadowPass::VKShadowPass(VKContext& context, ResourceManager& resources,
		const ShadowSettings& settings, VKSkinningBlock& skinning)
	: m_context(context),
	  m_settings(settings),
	  m_directionalAtlas(
			  context.device(), atlasDescription(context, settings.directionalAtlasSize)),
	  m_localAtlas(context.device(), atlasDescription(context, settings.localAtlasSize)),
	  m_programs(resources.loadShader(
						 "assets/shaders/shadow_depth.vert", "assets/shaders/shadow_depth.frag"),
			  resources.loadShader("assets/shaders/shadow_depth_instanced.vert",
					  "assets/shaders/shadow_depth.frag"),
			  resources.loadShader("assets/shaders/shadow_depth_skinned.vert",
					  "assets/shaders/shadow_depth.frag"),
			  skinning) {}

void VKShadowPass::drawCasters(VKCommands& commands, const std::vector<RenderItem>& casters,
		const Matrix4& viewProjection) {
	m_batches.build(casters, DrawGrouping::ByMesh);
	const VKSlice transforms = uploadTransforms(casters, m_batches);
	for (const DrawBatch& batch : m_batches.batches()) {
		const RenderItem& first = casters[m_batches.order()[batch.first]];
		if (first.isSkinned()) {
			const VKShader& program = m_programs.prepare(commands, first);
			commands.pushConstants(ShadowPushConstants{first.model, viewProjection});
			drawMesh(commands, program, *first.mesh);
			continue;
		}
		const VKShader& program = m_programs.prepareInstanced(commands);
		commands.pushConstants(viewProjection);
		drawInstances(commands, program, *first.mesh, transforms, batch);
	}
}

void VKShadowPass::drawAtlas(VKCommands& commands, VKImage& atlas, ShadowAtlasKind kind,
		const ShadowPlan& plan, const std::vector<std::vector<RenderItem>>& castersPerView,
		const std::function<void(size_t)>& extraCasters) {
	const bool used = std::any_of(plan.views.begin(), plan.views.end(),
			[kind](const ShadowView& view) { return view.atlas == kind; });
	if (!used) return;
	VKRenderPass pass;
	pass.depth.image = &atlas;
	pass.depth.clear = true;
	pass.depth.clearValue.depthStencil = {1.0f, 0};
	commands.beginRendering(pass);
	commands.setDepthBias(kConstantBias, kSlopeBias);
	m_programs.reset();
	for (size_t i = 0; i < plan.views.size(); i++) {
		const ShadowView& view = plan.views[i];
		if (view.atlas != kind) continue;
		const float size = static_cast<float>(view.tile.size);
		commands.setViewport(
				static_cast<float>(view.tile.x), static_cast<float>(view.tile.y), size, size);
		commands.setScissor(static_cast<int32_t>(view.tile.x), static_cast<int32_t>(view.tile.y),
				view.tile.size, view.tile.size);
		commands.setState(shadowCasterState());
		if (i < castersPerView.size()) {
			drawCasters(commands, castersPerView[i], view.viewProjection);
		}
		if (extraCasters) {
			extraCasters(i);
			m_programs.reset();
		}
	}
	commands.endRendering();
}

void VKShadowPass::execute(VKCommands& commands, const ShadowPlan& plan,
		const std::vector<std::vector<RenderItem>>& castersPerView,
		const std::function<void(size_t)>& extraCasters) {
	drawAtlas(commands, m_directionalAtlas, ShadowAtlasKind::Directional, plan, castersPerView,
			extraCasters);
	drawAtlas(commands, m_localAtlas, ShadowAtlasKind::Local, plan, castersPerView, extraCasters);
	commands.transition({{&m_directionalAtlas, VKUse::Sampled}, {&m_localAtlas, VKUse::Sampled}});
	commands.bindTexture(SAMPLER_BINDING_SHADOW_DIRECTIONAL, m_directionalAtlas.sampled());
	commands.bindTexture(SAMPLER_BINDING_SHADOW_LOCAL, m_localAtlas.sampled());
	commands.bindBlock(UBO_BINDING_SHADOWS,
			m_context.frames().memory().uniform(&plan.gpuData, sizeof(plan.gpuData)));
}

}  // namespace bird::vk
