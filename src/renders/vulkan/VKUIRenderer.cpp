#include "VKUIRenderer.h"

#include <cstddef>

#include "../../scene/2D/UIDrawList.h"
#include "../generic/FrameStats.h"
#include "VKTexture.h"

namespace bird::vk {

namespace {

/** Locations match assets/shaders/ui.vert. */
const VKVertexLayout& vertexLayout() {
	static const VKVertexLayout layout({{0, sizeof(UIVertex), VK_VERTEX_INPUT_RATE_VERTEX}},
			{{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(UIVertex, position)},
					{1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(UIVertex, color)},
					{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(UIVertex, uv)},
					{3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(UIVertex, clip)},
					{4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(UIVertex, shape)},
					{5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(UIVertex, style)},
					{6, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(UIVertex, borderColor)}});
	return layout;
}

}  // namespace

void VKUIRenderer::draw(VKCommands& commands, VKFrameMemory& memory, const UIDrawList& list,
		const Texture* atlas) const {
	if (list.indices().empty()) return;
	const VKSlice vertices = memory.vertices(
			list.vertices().data(), list.vertices().size() * sizeof(UIVertex));
	const VKSlice indices = memory.vertices(
			list.indices().data(), list.indices().size() * sizeof(uint32_t));
	VKRenderState state;
	state.blend = VKBlend::Alpha;
	commands.setState(state);
	commands.setVertexLayout(vertexLayout());
	commands.bindVertexBuffer(0, vertices.buffer, vertices.offset);
	commands.bindIndexBuffer(indices.buffer, indices.offset);
	for (const UIDrawCommand& command : list.commands()) {
		const Texture* texture = command.texture ? command.texture : atlas;
		if (!texture) continue;
		commands.bindTexture(0, sampledImage(*texture));
		commands.drawIndexed(static_cast<uint32_t>(command.indexCount), 1,
				static_cast<uint32_t>(command.firstIndex));
		frame_stats::recordDraw(command.indexCount / 3);
	}
}

}  // namespace bird::vk
