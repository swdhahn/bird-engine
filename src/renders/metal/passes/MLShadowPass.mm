#include "MLShadowPass.h"

#include <algorithm>

#include "../../../util/ResourceManager.h"

namespace bird::metal {

namespace {

std::shared_ptr<Texture> makeAtlas(uint32_t size) {
	return TextureBuilder(size, size, FORMAT_DEPTH32F).clampToEdge().depthCompare().build();
}

}  // namespace

MLShadowPass::MLShadowPass(
		ResourceManager& resources, const ShadowSettings& settings, MLSkinningBlock& skinning)
	: m_settings(settings),
	  m_directionalDepth(makeAtlas(settings.directionalAtlasSize)),
	  m_localDepth(makeAtlas(settings.localAtlasSize)),
	  m_programs(resources.loadShader(
						 "assets/shaders/shadow_depth.vert", "assets/shaders/shadow_depth.frag"),
			  resources.loadShader("assets/shaders/shadow_depth_skinned.vert",
					  "assets/shaders/shadow_depth.frag"),
			  skinning) {
	m_shadowBlock = BufferBuilder<ShadowUBOData>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
							.data(std::make_unique<ShadowUBOData[]>(1), 1)
							.bindingPoint(UBO_BINDING_SHADOWS)
							.build();
}

void MLShadowPass::execute(const ShadowPlan& plan,
		const std::vector<std::vector<RenderItem>>& castersPerView,
		const ExtraCasters& extraCasters) {
	ShadowUBOData data = plan.gpuData;
	m_shadowBlock->update(&data, 1, 0);
	renderAtlas(ShadowAtlasKind::Directional, plan, castersPerView, extraCasters);
	renderAtlas(ShadowAtlasKind::Local, plan, castersPerView, extraCasters);
}

void MLShadowPass::renderAtlas(ShadowAtlasKind atlas, const ShadowPlan& plan,
		const std::vector<std::vector<RenderItem>>& castersPerView,
		const ExtraCasters& extraCasters) {
	const bool used = std::any_of(plan.views.begin(), plan.views.end(),
			[atlas](const ShadowView& view) { return view.atlas == atlas; });
	if (!used) return;

	const bool directional = atlas == ShadowAtlasKind::Directional;
	const Texture& target = directional ? *m_directionalDepth : *m_localDepth;
	MLRenderEncoder encoder(
			MLPassBuilder().depth(native(target).storage(), MTLLoadActionClear),
			directional ? "Directional shadows" : "Local shadows");
	encoder.setDepth(MLDepthFunc::Less, true);
	encoder.setDepthClamp(true);  // casters behind the near plane still occlude
	encoder.setDepthBias(4.0f, 2.0f);

	for (size_t index = 0; index < plan.views.size(); index++) {
		const ShadowView& view = plan.views[index];
		if (view.atlas != atlas) continue;
		encoder.setViewport(view.tile.x, view.tile.y, view.tile.size, view.tile.size);
		encoder.setCull(MLCull::None);
		if (index < castersPerView.size()) {
			for (const RenderItem& caster : castersPerView[index]) {
				MLShader& program = m_programs.prepare(caster);
				const ShadowPushConstants push{caster.model, view.viewProjection};
				program.setPushConstants(&push, sizeof(push));
				encoder.setProgram(program);
				encoder.draw(native(*caster.mesh));
			}
		}
		if (extraCasters) extraCasters(index, encoder);
	}
}

void MLShadowPass::bindForSampling() {
	m_shadowBlock->bindToBindingPoint();
	bindTexture(SAMPLER_BINDING_SHADOW_DIRECTIONAL, *m_directionalDepth);
	bindTexture(SAMPLER_BINDING_SHADOW_LOCAL, *m_localDepth);
}

}  // namespace bird::metal
