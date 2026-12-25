#include "MLParticleRenderer.h"

#include <algorithm>
#include <cstddef>

#include "../../util/ResourceManager.h"
#include "../generic/GpuLayouts.h"

namespace bird::metal {

MLParticleRenderer::MLParticleRenderer(ResourceManager& resources)
	: m_shader(resources.loadShader("assets/shaders/particle.vert", "assets/shaders/particle.frag")),
	  m_white(TextureBuilder(new uint8_t[4]{255, 255, 255, 255}, 1, 1, FORMAT_8RGBA)
					  .clampToEdge()
					  .build()) {
	ensureIndexCapacity(ParticleEmitter::kDefaultCapacity);
}

void MLParticleRenderer::ensureIndexCapacity(size_t quadCount) {
	if (quadCount <= m_indexedQuads) return;
	size_t capacity = std::max<size_t>(ParticleEmitter::kDefaultCapacity, m_indexedQuads);
	while (capacity < quadCount) capacity *= 2;
	// Frames in flight keep the old buffer alive.
	m_indices = [MLContext::current().device() newBufferWithLength:capacity * 6 * sizeof(uint32_t)
														   options:MTLResourceStorageModeShared];
	m_indices.label = @"Particle indices";
	auto* index = static_cast<uint32_t*>(m_indices.contents);
	for (uint32_t quad = 0; quad < capacity; quad++) {
		for (uint32_t corner : {0, 1, 2, 0, 2, 3}) *index++ = quad * 4 + corner;
	}
	m_indexedQuads = capacity;
}

void MLParticleRenderer::draw(const std::vector<ParticleEmitter*>& emitters,
		const Matrix4& cameraView, const WorldVector3& renderOrigin, MLRenderEncoder& encoder) {
	if (emitters.empty()) return;

	// The rows of the view matrix are the camera's axes.
	const Matrix3 axes = glm::transpose(Matrix3(cameraView));
	const Vector3 right = glm::normalize(axes[0]);
	const Vector3 up = glm::normalize(axes[1]);
	const Vector3 forward = -glm::normalize(axes[2]);

	encoder.setDepth(MLDepthFunc::LessEqual, false);
	encoder.setCull(MLCull::None);
	MLShader& shader = native(*m_shader);
	encoder.setProgram(shader);
	encoder.clearStreams();
	for (ParticleEmitter* emitter : emitters) {
		if (emitter == nullptr || emitter->getActiveCount() == 0) continue;
		const size_t quads = emitter->getActiveCount();
		ensureIndexCapacity(quads);
		const size_t vertices = emitter->buildBillboardQuads(right, up, forward, renderOrigin);
		if (vertices == 0) continue;

		const bool additive = emitter->getBlendMode() == ParticleBlendMode::Additive;
		encoder.setBlend(additive ? MLBlend::AdditiveAlpha : MLBlend::Alpha);
		const auto& texture = emitter->getTexture();
		bindTexture(0, texture ? *texture : *m_white);
		const ParticlePushConstants push{
				Vector4(texture ? 1.0f : 0.0f, additive ? 1.0f : 0.0f, 0.0f, 0.0f)};
		shader.setPushConstants(&push, sizeof(push));

		const MLSlice data = MLContext::current().arena().upload(
				emitter->getQuadVertices(), vertices * sizeof(ParticleQuadVertex));
		constexpr uint8_t kStride = sizeof(ParticleQuadVertex);
		encoder.setStream(0, data.at(offsetof(ParticleQuadVertex, position)),
				{MTLVertexFormatFloat3, kStride});
		encoder.setStream(
				1, data.at(offsetof(ParticleQuadVertex, uv)), {MTLVertexFormatFloat2, kStride});
		encoder.setStream(
				2, data.at(offsetof(ParticleQuadVertex, color)), {MTLVertexFormatFloat4, kStride});
		encoder.drawIndexed(static_cast<uint32_t>(quads * 6), {m_indices, 0});
	}
}

}  // namespace bird::metal
