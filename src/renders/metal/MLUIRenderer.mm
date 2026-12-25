#include "MLUIRenderer.h"

#include <cstddef>

#include "../../scene/2D/UIDrawList.h"
#include "../../util/ResourceManager.h"

namespace bird::metal {

namespace {

struct Attribute {
	size_t offset;
	MTLVertexFormat format;
};

/** In the order of the locations in assets/shaders/ui.vert. */
constexpr Attribute kAttributes[] = {
		{offsetof(UIVertex, position), MTLVertexFormatFloat2},
		{offsetof(UIVertex, color), MTLVertexFormatFloat4},
		{offsetof(UIVertex, uv), MTLVertexFormatFloat2},
		{offsetof(UIVertex, clip), MTLVertexFormatFloat4},
		{offsetof(UIVertex, shape), MTLVertexFormatFloat4},
		{offsetof(UIVertex, style), MTLVertexFormatFloat4},
		{offsetof(UIVertex, borderColor), MTLVertexFormatFloat4},
};

}  // namespace

MLUIRenderer::MLUIRenderer(ResourceManager& resources)
	: m_shader(resources.loadShader("assets/shaders/ui.vert", "assets/shaders/ui.frag")) {}

void MLUIRenderer::draw(const UIDrawList& list, const Texture* atlas, MLRenderEncoder& encoder) {
	if (list.indices().empty()) return;
	MLFrameArena& arena = MLContext::current().arena();
	const MLSlice vertices =
			arena.upload(list.vertices().data(), list.vertices().size() * sizeof(UIVertex));
	const MLSlice indices =
			arena.upload(list.indices().data(), list.indices().size() * sizeof(uint32_t));

	encoder.setProgram(native(*m_shader));
	encoder.setBlend(MLBlend::Alpha);
	encoder.setCull(MLCull::None);
	encoder.disableDepth();
	encoder.clearStreams();
	uint32_t location = 0;
	for (const Attribute& attribute : kAttributes) {
		encoder.setStream(location++, vertices.at(attribute.offset),
				{static_cast<uint8_t>(attribute.format), sizeof(UIVertex)});
	}
	for (const UIDrawCommand& command : list.commands()) {
		const Texture* texture = command.texture ? command.texture : atlas;
		if (texture == nullptr) continue;
		bindTexture(0, *texture);
		encoder.drawIndexed(command.indexCount, indices, command.firstIndex);
	}
}

}  // namespace bird::metal
