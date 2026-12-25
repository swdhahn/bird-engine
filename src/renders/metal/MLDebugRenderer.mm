#include "MLDebugRenderer.h"

#include <cstddef>
#include <iterator>

#include "../../util/ResourceManager.h"
#include "../DebugDraw.h"

namespace bird::metal {

namespace {

/** Layer origin relative to the render origin, in assets/shaders/debug_line.vert. */
constexpr uint32_t kOffsetLocation = 2;

void drawLines(const MLSlice& vertices, size_t count, const Vector3& offset,
		MLRenderEncoder& encoder) {
	constexpr uint8_t kStride = sizeof(DebugVertex);
	encoder.setStream(
			0, vertices.at(offsetof(DebugVertex, position)), {MTLVertexFormatFloat3, kStride});
	encoder.setStream(
			1, vertices.at(offsetof(DebugVertex, color)), {MTLVertexFormatFloat4, kStride});
	encoder.setConstant(kOffsetLocation, Vector4(offset, 1.0f));
	encoder.drawArrays(MTLPrimitiveTypeLine, static_cast<uint32_t>(count));
}

void drawTransient(const std::vector<DebugVertex>& vertices, MLRenderEncoder& encoder) {
	if (vertices.empty()) return;
	const MLSlice data = MLContext::current().arena().upload(
			vertices.data(), vertices.size() * sizeof(DebugVertex));
	drawLines(data, vertices.size(), Vector3(0.0f), encoder);
}

}  // namespace

MLDebugRenderer::MLDebugRenderer(ResourceManager& resources)
	: m_shader(resources.loadShader(
			  "assets/shaders/debug_line.vert", "assets/shaders/debug_line.frag")) {}

void MLDebugRenderer::draw(const DebugDrawList& list, MLRenderEncoder& encoder) {
	// Free GPU copies of layers the list no longer has.
	for (auto it = m_layers.begin(); it != m_layers.end();) {
		it = list.cachedLayers().count(it->first) ? std::next(it) : m_layers.erase(it);
	}
	if (list.empty()) return;

	encoder.setProgram(native(*m_shader));
	encoder.setBlend(MLBlend::None);
	encoder.setCull(MLCull::None);
	if (list.drawOnTop) {
		encoder.disableDepth();
	} else {
		encoder.setDepth(MLDepthFunc::Less, true);
	}
	encoder.clearStreams();
	for (const auto& [key, source] : list.cachedLayers()) {
		if (!source.used || source.vertices.empty()) continue;
		Layer& layer = m_layers[key];
		if (layer.version != source.version) {
			auto* vertices = const_cast<DebugVertex*>(source.vertices.data());
			layer.vertices = std::make_unique<MLBuffer>(
					static_cast<BufferMode>(BUFFER_STAGED | BUFFER_ARRAY), vertices,
					source.vertices.size(), sizeof(DebugVertex));
			layer.vertices->initialize();
			layer.version = source.version;
		}
		drawLines(layer.vertices->slice(), source.vertices.size(),
				Vector3(source.origin - list.getOrigin()), encoder);
	}
	drawTransient(list.vertices(), encoder);
	encoder.disableDepth();
	drawTransient(list.overlayVertices(), encoder);
}

}  // namespace bird::metal
