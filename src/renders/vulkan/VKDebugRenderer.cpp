#include "VKDebugRenderer.h"

#include <cstddef>

#include "../DebugDraw.h"
#include "../generic/FrameStats.h"
#include "VKContext.h"

namespace bird::vk {

namespace {

constexpr uint32_t kVertexBinding = 0;
constexpr uint32_t kOffsetBinding = 1;

/** Locations match assets/shaders/debug_line.vert. */
const VKVertexLayout& vertexLayout() {
	static const VKVertexLayout layout(
			{{kVertexBinding, sizeof(DebugVertex), VK_VERTEX_INPUT_RATE_VERTEX},
					// One offset for all vertices of a draw.
					{kOffsetBinding, 0, VK_VERTEX_INPUT_RATE_VERTEX}},
			{{0, kVertexBinding, VK_FORMAT_R32G32B32_SFLOAT, offsetof(DebugVertex, position)},
					{1, kVertexBinding, VK_FORMAT_R32G32B32A32_SFLOAT,
							offsetof(DebugVertex, color)},
					{2, kOffsetBinding, VK_FORMAT_R32G32B32_SFLOAT, 0}});
	return layout;
}

void drawLines(VKCommands& commands, VkBuffer buffer, VkDeviceSize offset, size_t count) {
	commands.bindVertexBuffer(kVertexBinding, buffer, offset);
	commands.draw(static_cast<uint32_t>(count));
	frame_stats::recordDraw(0);	 // lines, not triangles
}

}  // namespace

void VKDebugRenderer::draw(
		VKCommands& commands, VKFrameMemory& memory, const DebugDrawList& list) {
	// Free the copies of layers that the list no longer has.
	for (auto it = m_layers.begin(); it != m_layers.end();) {
		it = list.cachedLayers().count(it->first) ? std::next(it) : m_layers.erase(it);
	}
	if (list.empty()) return;
	VKRenderState state;
	state.topology = VKTopology::Lines;
	state.depthTest = !list.drawOnTop;
	state.depthWrite = true;
	commands.setState(state);
	commands.setVertexLayout(vertexLayout());
	const auto bindOffset = [&](const Vector3& offset) {
		const VKSlice slice = memory.vertices(&offset, sizeof(offset));
		commands.bindVertexBuffer(kOffsetBinding, slice.buffer, slice.offset);
	};
	const auto drawTransient = [&](const std::vector<DebugVertex>& vertices) {
		const VKSlice slice =
				memory.vertices(vertices.data(), vertices.size() * sizeof(DebugVertex));
		drawLines(commands, slice.buffer, slice.offset, vertices.size());
	};

	for (const auto& [key, source] : list.cachedLayers()) {
		if (!source.used || source.vertices.empty()) continue;
		Layer& layer = m_layers[key];
		if (!layer.vertices || layer.version != source.version) {
			VKContext& context = VKContext::current();
			const VkDeviceSize size = source.vertices.size() * sizeof(DebugVertex);
			layer.vertices = std::make_unique<VKStorage>(context.device(), size,
					VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VKMemoryKind::Device);
			context.uploads().fillBuffer(*layer.vertices, source.vertices.data(), size);
			layer.version = source.version;
		}
		bindOffset(Vector3(source.origin - list.getOrigin()));
		drawLines(commands, layer.vertices->handle(), 0, source.vertices.size());
	}
	bindOffset(Vector3(0.0f));
	if (!list.vertices().empty()) drawTransient(list.vertices());
	if (!list.overlayVertices().empty()) {
		state.depthTest = false;
		commands.setState(state);
		drawTransient(list.overlayVertices());
	}
}

}  // namespace bird::vk
