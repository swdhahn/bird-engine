#include "MLRenderEncoder.h"

#include <stdexcept>
#include <string>

#include "../GraphicsPipeline.h"
#include "../generic/FrameStats.h"

namespace bird::metal {

namespace {

MTLCompareFunction compareFunction(MLDepthFunc func) {
	switch (func) {
		case MLDepthFunc::Less:
			return MTLCompareFunctionLess;
		case MLDepthFunc::LessEqual:
			return MTLCompareFunctionLessEqual;
		case MLDepthFunc::Greater:
			return MTLCompareFunctionGreater;
		case MLDepthFunc::Always:
			return MTLCompareFunctionAlways;
	}
	return MTLCompareFunctionAlways;
}

int8_t depthStateIndex(MLDepthFunc func, bool write) {
	return static_cast<int8_t>(static_cast<int8_t>(func) * 2 + (write ? 1 : 0));
}

id<MTLDepthStencilState> depthState(MLDepthFunc func, bool write) {
	static std::array<id<MTLDepthStencilState>, 8> cache;
	__strong id<MTLDepthStencilState>& state = cache[depthStateIndex(func, write)];
	if (state == nil) {
		MTLDepthStencilDescriptor* description = [MTLDepthStencilDescriptor new];
		description.depthCompareFunction = compareFunction(func);
		description.depthWriteEnabled = write;
		state = [MLContext::current().device() newDepthStencilStateWithDescriptor:description];
	}
	return state;
}

/** The two halves of a render encoder's argument table behind one interface. */
struct VertexStage {
	static void setBuffer(id<MTLRenderCommandEncoder> encoder, const MLSlice& slice, uint32_t slot) {
		[encoder setVertexBuffer:slice.buffer offset:slice.offset atIndex:slot];
	}
	static void setOffset(id<MTLRenderCommandEncoder> encoder, size_t offset, uint32_t slot) {
		[encoder setVertexBufferOffset:offset atIndex:slot];
	}
	static void setBytes(id<MTLRenderCommandEncoder> encoder, const void* data, uint32_t size) {
		[encoder setVertexBytes:data length:size atIndex:slots::kPushConstants];
	}
	static void setTexture(id<MTLRenderCommandEncoder> encoder, id<MTLTexture> value, uint32_t slot) {
		[encoder setVertexTexture:value atIndex:slot];
	}
	static void setSampler(
			id<MTLRenderCommandEncoder> encoder, id<MTLSamplerState> value, uint32_t slot) {
		[encoder setVertexSamplerState:value atIndex:slot];
	}
};

struct FragmentStage {
	static void setBuffer(id<MTLRenderCommandEncoder> encoder, const MLSlice& slice, uint32_t slot) {
		[encoder setFragmentBuffer:slice.buffer offset:slice.offset atIndex:slot];
	}
	static void setOffset(id<MTLRenderCommandEncoder> encoder, size_t offset, uint32_t slot) {
		[encoder setFragmentBufferOffset:offset atIndex:slot];
	}
	static void setBytes(id<MTLRenderCommandEncoder> encoder, const void* data, uint32_t size) {
		[encoder setFragmentBytes:data length:size atIndex:slots::kPushConstants];
	}
	static void setTexture(id<MTLRenderCommandEncoder> encoder, id<MTLTexture> value, uint32_t slot) {
		[encoder setFragmentTexture:value atIndex:slot];
	}
	static void setSampler(
			id<MTLRenderCommandEncoder> encoder, id<MTLSamplerState> value, uint32_t slot) {
		[encoder setFragmentSamplerState:value atIndex:slot];
	}
};

}  // namespace

MLPassBuilder& MLPassBuilder::color(
		id<MTLTexture> texture, MTLLoadAction load, MTLClearColor clear) {
	MTLRenderPassColorAttachmentDescriptor* target = m_pass.colorAttachments[m_colors++];
	target.texture = texture;
	target.loadAction = load;
	target.storeAction = MTLStoreActionStore;
	target.clearColor = clear;
	return *this;
}

MLPassBuilder& MLPassBuilder::skip() {
	m_colors++;
	return *this;
}

MLPassBuilder& MLPassBuilder::face(uint32_t level, uint32_t face) {
	m_pass.colorAttachments[m_colors - 1].level = level;
	m_pass.colorAttachments[m_colors - 1].slice = face;
	return *this;
}

MLPassBuilder& MLPassBuilder::plane(uint32_t plane) {
	m_pass.colorAttachments[m_colors - 1].depthPlane = plane;
	return *this;
}

MLPassBuilder& MLPassBuilder::depth(
		id<MTLTexture> texture, MTLLoadAction load, MTLStoreAction store) {
	m_pass.depthAttachment.texture = texture;
	m_pass.depthAttachment.loadAction = load;
	m_pass.depthAttachment.storeAction = store;
	m_pass.depthAttachment.clearDepth = 1.0;
	return *this;
}

MLRenderEncoder::MLRenderEncoder(const MLPassBuilder& pass, const char* name) {
	MTLRenderPassDescriptor* descriptor = pass.descriptor();
	id<MTLCommandBuffer> commands = MLContext::current().commandBuffer();
	MLContext::current().timer().time(descriptor, name);
	m_encoder = [commands renderCommandEncoderWithDescriptor:descriptor];
	if (m_encoder == nil) {
		throw std::runtime_error(std::string("Metal refused the render pass ") + name);
	}
	m_encoder.label = @(name);
	const auto cover = [this](id<MTLTexture> texture, NSUInteger level) {
		if (texture == nil) return;
		m_width = std::max<uint32_t>(1, static_cast<uint32_t>(texture.width >> level));
		m_height = std::max<uint32_t>(1, static_cast<uint32_t>(texture.height >> level));
	};
	for (uint32_t i = 0; i < MLPipelineKey::kColorTargets; i++) {
		MTLRenderPassColorAttachmentDescriptor* target = descriptor.colorAttachments[i];
		m_key.colors[i] = static_cast<uint16_t>(target.texture.pixelFormat);
		cover(target.texture, target.level);
	}
	cover(descriptor.depthAttachment.texture, 0);
	m_key.depth = static_cast<uint16_t>(descriptor.depthAttachment.texture.pixelFormat);
	m_hasDepth = descriptor.depthAttachment.texture != nil;
	// The baked y flip mirrors every triangle.
	[m_encoder setFrontFacingWinding:MTLWindingClockwise];
	disableDepth();
}

MLRenderEncoder::~MLRenderEncoder() {
	[m_encoder endEncoding];
}

void MLRenderEncoder::setViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
	// Row 0 is the bottom of the picture, so OpenGL's rectangle fits as it is.
	[m_encoder setViewport:MTLViewport{static_cast<double>(x), static_cast<double>(y),
								   static_cast<double>(width), static_cast<double>(height), 0.0,
								   1.0}];
	[m_encoder setScissorRect:MTLScissorRect{x, y, width, height}];
}

void MLRenderEncoder::setBlend(MLBlend blend) {
	if (m_key.blend == blend) return;
	m_key.blend = blend;
	m_pipelineDirty = true;
}

void MLRenderEncoder::setCull(MLCull cull) {
	if (m_cull == cull) return;
	m_cull = cull;
	[m_encoder setCullMode:cull == MLCull::None	  ? MTLCullModeNone
						   : cull == MLCull::Back ? MTLCullModeBack
												  : MTLCullModeFront];
}

void MLRenderEncoder::setDepth(MLDepthFunc func, bool write) {
	const int8_t index = depthStateIndex(func, write);
	if (!m_hasDepth || m_depthState == index) return;
	m_depthState = index;
	[m_encoder setDepthStencilState:depthState(func, write)];
}

void MLRenderEncoder::setDepthClamp(bool enabled) {
	if (m_depthClamp == enabled) return;
	m_depthClamp = enabled;
	[m_encoder setDepthClipMode:enabled ? MTLDepthClipModeClamp : MTLDepthClipModeClip];
}

void MLRenderEncoder::setDepthBias(float constant, float slope) {
	if (m_biasConstant == constant && m_biasSlope == slope) return;
	m_biasConstant = constant;
	m_biasSlope = slope;
	[m_encoder setDepthBias:constant slopeScale:slope clamp:0.0f];
}

void MLRenderEncoder::setProgram(MLShader& program, bool opaque) {
	if (m_program == &program && m_key.opaque == opaque) return;
	m_program = &program;
	m_key.opaque = opaque;
	m_pipelineDirty = true;
}

void MLRenderEncoder::clearStreams() {
	for (uint32_t location = 0; location < slots::kStreams; location++) {
		if (m_key.vertices[location].format != MTLVertexFormatInvalid) m_pipelineDirty = true;
		m_key.vertices[location] = {};
	}
	m_constantStreams = 0;
}

void MLRenderEncoder::setStream(
		uint32_t location, const MLSlice& data, const MLVertexStream& stream) {
	if (!(m_key.vertices.at(location) == stream)) {
		m_key.vertices[location] = stream;
		m_pipelineDirty = true;
	}
	m_streams[location] = data;
	m_constantStreams &= ~(1u << location);
}

void MLRenderEncoder::setConstant(uint32_t location, const Vector4& value) {
	if (m_key.vertices.at(location).format != MTLVertexFormatInvalid) {
		m_key.vertices[location] = {};
		m_pipelineDirty = true;
	}
	m_constants[location] = value;
	m_constantStreams |= 1u << location;
	m_constantsDirty |= 1u << location;
}

void MLRenderEncoder::bindStreams() {
	const uint32_t integers = m_program->integerStreams();
	for (uint32_t mask = m_program->streamMask(); mask != 0; mask &= mask - 1) {
		const uint32_t location = static_cast<uint32_t>(__builtin_ctz(mask));
		const uint32_t bit = 1u << location;
		const uint32_t slot = slots::kFirstStream + location;
		MLSlice data = m_streams[location];
		if (m_key.vertices[location].format == MTLVertexFormatInvalid) {
			if ((m_constantStreams & bit) != 0) {
				if ((m_constantsDirty & bit) == 0 && m_boundStreams[location].buffer == nil) continue;
				[m_encoder setVertexBytes:&m_constants[location] length:sizeof(Vector4) atIndex:slot];
				m_constantsDirty &= ~bit;
				m_boundStreams[location] = {};
				continue;
			}
			data = {MLContext::current().defaults(),
					(integers & bit) != 0 ? MLContext::kZerosOffset : 0};
		}
		MLSlice& bound = m_boundStreams[location];
		if (bound == data) continue;
		if (bound.buffer == data.buffer) {
			VertexStage::setOffset(m_encoder, data.offset, slot);
		} else {
			VertexStage::setBuffer(m_encoder, data, slot);
		}
		bound = data;
		m_constantsDirty |= bit;  // the bytes set before are gone
	}
}

template <typename Stage>
void MLRenderEncoder::bindStage(const MLStageBindings& used, StageCache& cache) {
	MLContext& context = MLContext::current();
	const MLBindingTable& table = context.bindings();
	for (uint8_t slot : used.uniforms) {
		MLBuffer* buffer = table.uniforms(slot);
		const MLSlice slice = buffer != nullptr
									  ? buffer->slice()
									  : MLSlice{context.defaults(), MLContext::kZerosOffset};
		MLSlice& bound = cache.uniforms[slot];
		if (bound == slice) continue;
		if (bound.buffer == slice.buffer) {
			Stage::setOffset(m_encoder, slice.offset, slot);
		} else {
			Stage::setBuffer(m_encoder, slice, slot);
		}
		bound = slice;
	}
	for (const MLStageBindings::TextureSlot& wanted : used.textures) {
		const MLTextureBinding* binding = &table.texture(wanted.slot, wanted.kind);
		if (binding->texture == nil) binding = &context.fallbackTexture(wanted.kind, wanted.depth);
		if (cache.textures[wanted.slot] != binding->texture) {
			cache.textures[wanted.slot] = binding->texture;
			Stage::setTexture(m_encoder, binding->texture, wanted.slot);
		}
		if (cache.samplers[wanted.slot] != binding->sampler) {
			cache.samplers[wanted.slot] = binding->sampler;
			Stage::setSampler(m_encoder, binding->sampler, wanted.slot);
		}
	}
	if (used.pushConstants && cache.pushConstants != m_program->pushConstantVersion()) {
		cache.pushConstants = m_program->pushConstantVersion();
		Stage::setBytes(m_encoder, m_program->pushConstants(), m_program->pushConstantBytes());
	}
}

void MLRenderEncoder::prepare() {
	if (m_program == nullptr) throw std::logic_error("MLRenderEncoder: draw without a program");
	if (m_pipelineDirty) {
		// Streams the program ignores must not multiply its pipelines.
		MLPipelineKey key = m_key;
		for (uint32_t location = 0; location < slots::kStreams; location++) {
			if ((m_program->streamMask() & 1u << location) == 0) key.vertices[location] = {};
		}
		if (m_boundProgram != m_program || !(m_boundKey == key)) {
			m_pipeline = &m_program->pipeline(key);
			[m_encoder setRenderPipelineState:m_pipeline->state];
			m_boundProgram = m_program;
			m_boundKey = key;
		}
		m_pipelineDirty = false;
	}
	bindStreams();
	bindStage<VertexStage>(m_pipeline->vertex, m_vertexCache);
	bindStage<FragmentStage>(m_pipeline->fragment, m_fragmentCache);
}

void MLRenderEncoder::draw(const MLMesh& mesh) {
	const uint32_t count = mesh.indexCount();
	if (count == 0) return;
	mesh.bindStreams(*this);
	drawIndexed(count, mesh.indices());
}

void MLRenderEncoder::drawFullscreenQuad() {
	draw(native(*GraphicsPipeline::s_quad_mesh));
}

void MLRenderEncoder::drawArrays(MTLPrimitiveType primitive, uint32_t count) {
	if (count == 0) return;
	prepare();
	[m_encoder drawPrimitives:primitive vertexStart:0 vertexCount:count];
	frame_stats::recordDraw(primitive == MTLPrimitiveTypeTriangle ? count / 3 : 0);
}

void MLRenderEncoder::drawIndexed(uint32_t indexCount, const MLSlice& indices, uint32_t firstIndex,
		uint32_t instances, uint32_t firstInstance) {
	if (indexCount == 0 || instances == 0) return;
	prepare();
	[m_encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
						  indexCount:indexCount
						   indexType:MTLIndexTypeUInt32
						 indexBuffer:indices.buffer
				   indexBufferOffset:indices.offset + firstIndex * sizeof(uint32_t)
					   instanceCount:instances
						  baseVertex:0
						baseInstance:firstInstance];
	frame_stats::recordDraw(static_cast<uint64_t>(indexCount / 3) * instances);
}

void MLRenderEncoder::drawIndexedIndirect(const MLSlice& indices, const MLSlice& arguments) {
	prepare();
	[m_encoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle
						   indexType:MTLIndexTypeUInt32
						 indexBuffer:indices.buffer
				   indexBufferOffset:indices.offset
					  indirectBuffer:arguments.buffer
				indirectBufferOffset:arguments.offset];
}

void bindTexture(uint32_t slot, const Texture& texture) {
	bindTexture(slot, MLTextureKind::Flat, native(texture).binding());
}

void bindTexture(uint32_t slot, MLTextureKind kind, const MLTextureBinding& binding) {
	MLContext::current().bindings().setTexture(slot, kind, binding);
}

}  // namespace bird::metal
