#include "VKParticleRenderer.h"

#include <algorithm>
#include <cstddef>

#include "../../util/ResourceManager.h"
#include "../generic/FrameStats.h"
#include "../generic/GpuLayouts.h"
#include "VKTexture.h"

namespace bird::vk {

namespace {

/** Locations match assets/shaders/particle.vert. */
const VKVertexLayout& vertexLayout() {
	static const VKVertexLayout layout(
			{{0, sizeof(ParticleQuadVertex), VK_VERTEX_INPUT_RATE_VERTEX}},
			{{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleQuadVertex, position)},
					{1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleQuadVertex, uv)},
					{2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleQuadVertex, color)}});
	return layout;
}

/** A row of the view matrix: one of the camera's axes in world space. */
Vector3 viewAxis(const Matrix4& view, int row) {
	return glm::normalize(Vector3(view[0][row], view[1][row], view[2][row]));
}

}  // namespace

VKParticleRenderer::VKParticleRenderer(VKContext& context, ResourceManager& resources)
	: m_context(context),
	  m_shader(resources.loadShader(
			  "assets/shaders/particle.vert", "assets/shaders/particle.frag")) {
	VKImageDescription description;
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	description.sampler = context.samplers().get({});
	m_white = std::make_unique<VKImage>(context.device(), description);
	const uint32_t white = 0xFFFFFFFF;
	context.uploads().fillImage(*m_white, &white, sizeof(white));
	ensureIndices(ParticleEmitter::kDefaultCapacity);
}

void VKParticleRenderer::ensureIndices(size_t quadCount) {
	if (quadCount <= m_indexedQuads) return;
	m_indexedQuads = std::max(quadCount, m_indexedQuads * 2);
	std::vector<uint32_t> indices(m_indexedQuads * 6);
	constexpr uint32_t kCorners[6] = {0, 1, 2, 0, 2, 3};
	for (size_t i = 0; i < indices.size(); i++) {
		indices[i] = static_cast<uint32_t>(i / 6 * 4) + kCorners[i % 6];
	}
	const VkDeviceSize size = indices.size() * sizeof(uint32_t);
	m_indices = std::make_unique<VKStorage>(
			m_context.device(), size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VKMemoryKind::Device);
	m_context.uploads().fillBuffer(*m_indices, indices.data(), size);
}

void VKParticleRenderer::draw(VKCommands& commands, const std::vector<ParticleEmitter*>& emitters,
		const Matrix4& cameraView, const WorldVector3& renderOrigin) {
	if (emitters.empty()) return;
	const Vector3 right = viewAxis(cameraView, 0);
	const Vector3 up = viewAxis(cameraView, 1);
	const Vector3 forward = -viewAxis(cameraView, 2);
	VKRenderState state;
	state.depthTest = true;
	state.depthFunc = VKDepthFunc::LessEqual;
	commands.setVertexLayout(vertexLayout());
	commands.bindProgram(static_cast<const VKShader&>(*m_shader));
	for (ParticleEmitter* emitter : emitters) {
		if (emitter == nullptr || emitter->getActiveCount() == 0) continue;
		const size_t vertexCount =
				emitter->buildBillboardQuads(right, up, forward, renderOrigin);
		if (vertexCount == 0) continue;
		const size_t quadCount = vertexCount / 4;
		ensureIndices(quadCount);
		const VKSlice vertices = m_context.frames().memory().vertices(
				emitter->getQuadVertices(), vertexCount * sizeof(ParticleQuadVertex));
		const bool additive = emitter->getBlendMode() == ParticleBlendMode::Additive;
		state.blend = additive ? VKBlend::AdditiveAlpha : VKBlend::Alpha;
		commands.setState(state);
		const auto& texture = emitter->getTexture();
		commands.bindTexture(0, texture ? sampledImage(*texture) : m_white->sampled());
		commands.pushConstants(ParticlePushConstants{
				Vector4(texture ? 1.0f : 0.0f, additive ? 1.0f : 0.0f, 0.0f, 0.0f)});
		commands.bindVertexBuffer(0, vertices.buffer, vertices.offset);
		commands.bindIndexBuffer(m_indices->handle());
		commands.drawIndexed(static_cast<uint32_t>(quadCount * 6));
		frame_stats::recordDraw(static_cast<uint64_t>(quadCount) * 2);
	}
}

}  // namespace bird::vk
