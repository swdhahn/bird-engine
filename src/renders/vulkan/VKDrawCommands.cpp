#include "VKDrawCommands.h"

#include "../GraphicsPipeline.h"
#include "../generic/FrameStats.h"
#include "VKContext.h"
#include "VKMesh.h"
#include "VKTexture.h"

namespace bird::vk {

void bindMaterial(VKCommands& commands, Material& material) {
	material.acquireUniformBuffer()->bindToBindingPoint();
	material.bindCustomResources();
	for (uint32_t slot = 0; slot < static_cast<uint32_t>(TextureSlot::Count); slot++) {
		const auto& texture = material.getTexture(static_cast<TextureSlot>(slot));
		// A slot left as the last pass had it could hold another kind of image.
		commands.bindTexture(slot, texture ? sampledImage(*texture)
										   : VKContext::current().emptyTexture(slot));
	}
}

VKCull materialCull(const Material& material) {
	return material.isDoubleSided() ? VKCull::None : VKCull::Back;
}

void drawMesh(VKCommands& commands, const VKShader& program, const Mesh& mesh) {
	const auto& source = static_cast<const VKMesh&>(mesh);
	const uint32_t streams = source.streamMask() & program.vertexInputMask();
	commands.setVertexLayout(meshVertexLayout(streams));
	source.bind(commands, streams);
	commands.drawIndexed(source.indexCount());
	frame_stats::recordDraw(source.indexCount() / 3);
}

void drawItems(VKCommands& commands, const std::vector<RenderItem>& items,
		VKMeshPrograms& programs, VKRenderState state) {
	const Material* bound = nullptr;
	for (const RenderItem& item : items) {
		if (item.material != bound) {
			bindMaterial(commands, *item.material);
			state.cull = materialCull(*item.material);
			commands.setState(state);
			bound = item.material;
		}
		const VKShader& program = programs.prepare(commands, item);
		commands.pushConstants(ObjectPushConstants{item.model});
		drawMesh(commands, program, *item.mesh);
	}
}

void drawFullscreenQuad(VKCommands& commands, const VKShader& program) {
	drawMesh(commands, program, *GraphicsPipeline::s_quad_mesh);
}

}  // namespace bird::vk
