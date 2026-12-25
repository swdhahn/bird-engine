#include "MLGBufferPass.h"

#include "../../../util/ResourceManager.h"
#include "../MLDrawCommands.h"

namespace bird::metal {

MLGBufferPass::MLGBufferPass(ResourceManager& resources, MLSkinningBlock& skinning)
	: m_programs(resources.loadShader("assets/shaders/mesh.vert", "assets/shaders/gbuffer.frag"),
			  resources.loadShader(
					  "assets/shaders/mesh_skinned.vert", "assets/shaders/gbuffer.frag"),
			  skinning, SurfaceOverride::Allow) {}

void MLGBufferPass::execute(const std::vector<RenderItem>& items, const MLRenderTargets& targets,
		const Vector3& clearColor, const std::function<void(MLRenderEncoder&)>& extraDraws) {
	MLRenderEncoder encoder(
			MLPassBuilder()
					.color(targets.albedoOcclusion().storage(), MTLLoadActionClear)
					.color(targets.normalRoughnessMetallic().storage(), MTLLoadActionClear)
					.color(targets.hdrColor().storage(), MTLLoadActionClear,
							MTLClearColorMake(clearColor.x, clearColor.y, clearColor.z, 1.0))
					.depth(targets.depth().storage(), MTLLoadActionClear),
			"G-buffer");
	encoder.setDepth(MLDepthFunc::Less, true);
	drawItems(items, m_programs, encoder);
	if (extraDraws) extraDraws(encoder);
}

}  // namespace bird::metal
