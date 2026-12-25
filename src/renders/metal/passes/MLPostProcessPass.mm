#include "MLPostProcessPass.h"

#include <algorithm>
#include <iterator>

#include "../../../util/ResourceManager.h"

namespace bird::metal {

namespace {

template <typename T, uint8_t N>
std::unique_ptr<Buffer<T, N>> stream(BufferMode target, std::initializer_list<T> values) {
	auto data = std::make_unique<T[]>(values.size());
	std::copy(values.begin(), values.end(), data.get());
	return BufferBuilder<T, N>(BUFFER_STAGED | target).data(std::move(data), values.size()).build();
}

std::shared_ptr<Mesh> buildPresentQuad() {
	return MeshBuilder()
			.setIndexBuffer(stream<uint32_t, 3>(BUFFER_ELEMENT_ARRAY, {0, 1, 2, 2, 1, 3}))
			.setVertexBuffer(stream<float, 3>(BUFFER_ARRAY,
					{-1.0f, -1.0f, 0.0f, -1.0f, 1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f}))
			.setTextureCoordBuffer(stream<float, 2>(
					BUFFER_ARRAY, {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f}))
			.build();
}

}  // namespace

MLPostProcessPass::MLPostProcessPass(ResourceManager& resources)
	: m_tonemapShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/tonemap.frag")),
	  m_fxaaShader(resources.loadShader(
			  "assets/shaders/passthrough.vert", "assets/shaders/fxaa.frag")),
	  m_presentQuad(buildPresentQuad()) {}

void MLPostProcessPass::toneMap(const MLRenderTargets& targets) {
	targets.bindGBuffer();
	bindTexture(0, targets.hdrColor());
	MLRenderEncoder encoder(
			MLPassBuilder().color(targets.ldrColor().storage(), MTLLoadActionDontCare),
			"Tone mapping");
	encoder.setProgram(native(*m_tonemapShader));
	encoder.drawFullscreenQuad();
}

void MLPostProcessPass::present(const MLRenderTargets& targets, MLRenderEncoder& encoder) {
	bindTexture(0, targets.ldrColor());
	encoder.setProgram(native(*m_fxaaShader));
	encoder.draw(native(*m_presentQuad));
}

}  // namespace bird::metal
