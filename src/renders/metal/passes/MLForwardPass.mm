#include "MLForwardPass.h"

#include "../../../util/ResourceManager.h"
#include "../MLDrawCommands.h"

namespace bird::metal {

MLForwardPass::MLForwardPass(ResourceManager& resources, MLSkinningBlock& skinning)
	: m_programs(resources.loadShader("assets/shaders/mesh.vert", "assets/shaders/forward.frag"),
			  resources.loadShader(
					  "assets/shaders/mesh_skinned.vert", "assets/shaders/forward.frag"),
			  skinning, SurfaceOverride::Allow),
	  m_particleRenderer(resources) {}

void MLForwardPass::execute(const RenderQueue& queue,
		const std::vector<ParticleEmitter*>& particleEmitters, const Matrix4& cameraView,
		const WorldVector3& renderOrigin, MLRenderEncoder& encoder) {
	encoder.setBlend(MLBlend::None);
	encoder.setDepth(MLDepthFunc::LessEqual, true);
	drawItems(queue.bucket(RenderBucket::ForwardOpaque), m_programs, encoder);

	// Blended surfaces test against depth but never write it, so that
	// overlapping transparent layers all remain visible.
	encoder.setDepth(MLDepthFunc::LessEqual, false);
	const Material* bound = nullptr;
	for (const RenderItem& item : queue.bucket(RenderBucket::Transparent)) {
		if (item.material != bound) {
			bindMaterial(*item.material, encoder);
			encoder.setBlend(item.material->getBlendMode() == BlendMode::Additive
									 ? MLBlend::AdditiveAlpha
									 : MLBlend::Alpha);
			encoder.setDepthClamp(!item.material->isNearClipped());
			bound = item.material;
		}
		drawItem(item, m_programs, encoder);
	}
	encoder.setDepthClamp(false);
	m_particleRenderer.draw(particleEmitters, cameraView, renderOrigin, encoder);
}

}  // namespace bird::metal
