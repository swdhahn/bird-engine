#include "MLRenderTargets.h"

#include "../generic/GpuLayouts.h"
#include "MLContext.h"
#include "MLRenderEncoder.h"

namespace bird::metal {

namespace {

std::shared_ptr<MLTexture> makeTarget(
		uint32_t width, uint32_t height, TextureFormat format, NSString* label) {
	TextureDescription options;
	options.width = width;
	options.height = height;
	options.format = format;
	options.clampToEdge = true;
	std::shared_ptr<MLTexture> target = MLTexture::create(std::move(options));
	target->storage().label = label;
	return target;
}

}  // namespace

MLRenderTargets::MLRenderTargets(uint32_t width, uint32_t height)
	: m_width(width), m_height(height) {
	m_albedoOcclusion = makeTarget(width, height,
			static_cast<TextureFormat>(FORMAT_8RGBA | FORMAT_SRGB), @"Albedo, occlusion");
	m_normalRoughnessMetallic =
			makeTarget(width, height, FORMAT_RGBA16F, @"Normal, roughness, metallic");
	m_hdrColor = makeTarget(width, height, FORMAT_RGBA16F, @"HDR color");
	m_depth = makeTarget(width, height, FORMAT_DEPTH32F, @"G-buffer depth");
	m_hdrDepth = makeTarget(width, height, FORMAT_DEPTH32F, @"HDR depth");
	m_ldrColor = makeTarget(width, height, FORMAT_8RGBA, @"LDR color");
}

void MLRenderTargets::copyDepth() {
	id<MTLBlitCommandEncoder> copy = [MLContext::current().commandBuffer() blitCommandEncoder];
	copy.label = @"Depth copy";
	[copy copyFromTexture:m_depth->storage() toTexture:m_hdrDepth->storage()];
	[copy endEncoding];
}

void MLRenderTargets::bindGBuffer() const {
	bindTexture(SAMPLER_BINDING_GBUFFER_ALBEDO, *m_albedoOcclusion);
	bindTexture(SAMPLER_BINDING_GBUFFER_NORMAL, *m_normalRoughnessMetallic);
	bindTexture(SAMPLER_BINDING_GBUFFER_DEPTH, *m_depth);
}

}  // namespace bird::metal
