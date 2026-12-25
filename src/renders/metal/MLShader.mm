#include "MLShader.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>

#include "../../platform/VFS.h"
#include "../generic/ShaderBinary.h"
#include "MLContext.h"

namespace bird::metal {

namespace {

/** SPIRV-Cross renames every entry point, since Metal reserves "main". */
NSString* const kEntryPoint = @"main0";

/** Distinguishes every state of every program; see pushConstantVersion(). */
uint64_t nextVersion() {
	static uint64_t version = 0;
	return ++version;
}

/**
 * Loads a baked stage through the platform VFS, as the OpenGL backend does.
 * @throws ShaderBinaryError when the file is missing or invalid.
 */
ShaderBinary readBakedStage(const std::string& path) {
	const std::optional<std::vector<uint8_t>> bytes = platform::VFS::get().readFile(path);
	if (!bytes) throw ShaderBinaryError("Missing shader binary " + path + " (run BuildTools)");
	try {
		return parseShaderBinary(*bytes);
	} catch (const ShaderBinaryError& error) {
		throw ShaderBinaryError(path + ": " + error.what());
	}
}

format::ShaderStageKind stageKind(ShaderPipeline stage) {
	switch (stage) {
		case VERTEX:
			return format::SHADER_STAGE_VERTEX;
		case FRAGMENT:
			return format::SHADER_STAGE_FRAGMENT;
		case COMPUTE:
			return format::SHADER_STAGE_COMPUTE;
		default:
			throw std::runtime_error("Metal has vertex, fragment and compute stages only.");
	}
}

/** How SPIRV-Cross spells GLSL's discard. */
constexpr const char* kDiscard = "discard_fragment();";

/** Compiles MSL, or returns the function made from the same source before. */
id<MTLFunction> compileStage(const std::string& path, std::string source) {
	struct Compiled {
		std::string source;
		id<MTLFunction> function;
	};
	static std::unordered_map<std::string, Compiled> cache;

	Compiled& cached = cache[path];
	if (cached.function != nil && cached.source == source) return cached.function;

	NSError* error = nil;
	MTLCompileOptions* options = [MTLCompileOptions new];
	options.languageVersion = MTLLanguageVersion2_3;
	id<MTLLibrary> library = [MLContext::current().device() newLibraryWithSource:@(source.c_str())
																		 options:options
																		   error:&error];
	id<MTLFunction> function = [library newFunctionWithName:kEntryPoint];
	if (function == nil) {
		throw std::runtime_error(path + ": shader compile failed:\n" +
								 (error ? error.localizedDescription.UTF8String : "no entry point"));
	}
	function.label = @(path.c_str());
	cached = {std::move(source), function};
	return function;
}

MLTextureKind textureKind(MTLTextureType type) {
	if (type == MTLTextureTypeCube) return MLTextureKind::Cube;
	if (type == MTLTextureType3D) return MLTextureKind::Volume;
	return MLTextureKind::Flat;
}

MLStageBindings collectBindings(NSArray<id<MTLBinding>>* bindings) {
	MLStageBindings result;
	for (id<MTLBinding> binding in bindings) {
		if (!binding.used) continue;
		const auto slot = static_cast<uint8_t>(binding.index);
		if (binding.type == MTLBindingTypeTexture) {
			const auto texture = static_cast<id<MTLTextureBinding>>(binding);
			result.textures.push_back(
					{slot, textureKind(texture.textureType), texture.isDepthTexture == YES});
		} else if (binding.type == MTLBindingTypeBuffer) {
			if (slot < slots::kUniformBlocks) result.uniforms.push_back(slot);
			if (slot == slots::kPushConstants) result.pushConstants = true;
		}
	}
	return result;
}

void configureBlend(MTLRenderPipelineColorAttachmentDescriptor* target, MLBlend blend) {
	if (blend == MLBlend::None) return;
	MTLBlendFactor source = MTLBlendFactorOne;
	MTLBlendFactor destination = MTLBlendFactorOne;
	if (blend == MLBlend::Alpha || blend == MLBlend::AdditiveAlpha) {
		source = MTLBlendFactorSourceAlpha;
	}
	if (blend == MLBlend::Alpha) destination = MTLBlendFactorOneMinusSourceAlpha;
	if (blend == MLBlend::Fog) destination = MTLBlendFactorSourceAlpha;
	target.blendingEnabled = YES;
	target.sourceRGBBlendFactor = source;
	target.sourceAlphaBlendFactor = source;
	target.destinationRGBBlendFactor = destination;
	target.destinationAlphaBlendFactor = destination;
}

bool isInteger(MTLDataType type) {
	return type != MTLDataTypeFloat && type != MTLDataTypeFloat2 && type != MTLDataTypeFloat3 &&
		   type != MTLDataTypeFloat4;
}

}  // namespace

size_t MLPipelineKeyHash::operator()(const MLPipelineKey& key) const {
	uint64_t hash = 14695981039346656037ull;  // FNV-1a over whole fields
	const auto mix = [&hash](uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
	for (const MLVertexStream& stream : key.vertices) {
		mix(stream.format | stream.stride << 8 | (stream.perInstance ? 1 : 0) << 16);
	}
	for (uint16_t color : key.colors) mix(color);
	mix(key.depth);
	mix(static_cast<uint64_t>(key.blend) << 1 | (key.opaque ? 1 : 0));
	return static_cast<size_t>(hash ^ hash >> 32);
}

MLShader::MLShader(const Stages& stages) : m_pushConstantVersion(nextVersion()) {
	@autoreleasepool {
		for (const auto& [path, stage] : stages) {
			const ShaderBinary binary = readBakedStage(path + ".bird");
			if (binary.stage != stageKind(stage)) {
				throw std::runtime_error(
						path + ": baked stage does not match the requested shader stage");
			}
			m_name += (m_name.empty() ? "" : " + ") + path.substr(path.find_last_of('/') + 1);
			m_pushConstantSize = std::max(m_pushConstantSize, binary.pushConstantSize);
			const std::string source = binary.variantText(format::SHADER_TARGET_MSL);
			id<MTLFunction> function = compileStage(path, source);
			if (stage == FRAGMENT && source.find(kDiscard) != std::string::npos) {
				m_discarding = {path, source};
			}
			if (stage == VERTEX) m_vertex = function;
			if (stage == FRAGMENT) m_fragment = function;
			if (stage == COMPUTE) {
				NSError* error = nil;
				m_compute = [MLContext::current().device() newComputePipelineStateWithFunction:function
																						 error:&error];
				if (m_compute == nil) {
					throw std::runtime_error(m_name + ": " + error.localizedDescription.UTF8String);
				}
			}
		}
		if (m_compute == nil && m_vertex == nil) {
			throw std::runtime_error(m_name + ": a program needs a vertex or a compute stage");
		}
		m_pushConstantBytes = (m_pushConstantSize + 15) / 16 * 16;
		for (MTLVertexAttribute* input in m_vertex.vertexAttributes) {
			if (!input.active) continue;
			if (input.attributeIndex >= slots::kStreams) {
				throw std::runtime_error(m_name + ": vertex attribute location out of range");
			}
			m_streamMask |= 1u << input.attributeIndex;
			if (isInteger(input.attributeType)) m_integerStreams |= 1u << input.attributeIndex;
		}
	}
}

MTLVertexDescriptor* MLShader::describeVertices(const MLVertexLayout& layout) const {
	MTLVertexDescriptor* vertices = [MTLVertexDescriptor vertexDescriptor];
	for (uint32_t location = 0; location < slots::kStreams; location++) {
		if ((m_streamMask & 1u << location) == 0) continue;
		const MLVertexStream& stream = layout[location];
		const uint32_t buffer = slots::kFirstStream + location;
		vertices.attributes[location].bufferIndex = buffer;
		if (stream.format == MTLVertexFormatInvalid) {
			const bool integer = (m_integerStreams & 1u << location) != 0;
			vertices.attributes[location].format =
					integer ? MTLVertexFormatUInt4 : MTLVertexFormatFloat4;
			vertices.layouts[buffer].stride = 16;
			vertices.layouts[buffer].stepFunction = MTLVertexStepFunctionConstant;
			vertices.layouts[buffer].stepRate = 0;
		} else {
			vertices.attributes[location].format = static_cast<MTLVertexFormat>(stream.format);
			vertices.layouts[buffer].stride = stream.stride;
			vertices.layouts[buffer].stepFunction = stream.perInstance
															? MTLVertexStepFunctionPerInstance
															: MTLVertexStepFunctionPerVertex;
		}
	}
	return vertices;
}

id<MTLFunction> MLShader::fragmentFunction(const MLPipelineKey& key) {
	const bool discards = !m_discarding.first.empty() && !key.opaque;
	const bool writesColor = std::any_of(key.colors.begin(), key.colors.end(),
			[](uint16_t format) { return format != MTLPixelFormatInvalid; });
	if (discards) return m_fragment;
	if (!writesColor) return nil;  // the rasterizer writes depth by itself
	if (m_discarding.first.empty()) return m_fragment;
	std::string source = m_discarding.second;
	for (size_t at = source.find(kDiscard); at != std::string::npos; at = source.find(kDiscard, at)) {
		source.replace(at, std::strlen(kDiscard), ";");
	}
	return compileStage(m_discarding.first + " (opaque)", std::move(source));
}

const MLPipelineState& MLShader::pipeline(const MLPipelineKey& key) {
	const auto found = m_pipelines.find(key);
	if (found != m_pipelines.end()) return found->second;

	@autoreleasepool {
		MTLRenderPipelineDescriptor* description = [MTLRenderPipelineDescriptor new];
		description.label = @(m_name.c_str());
		description.vertexFunction = m_vertex;
		description.fragmentFunction = fragmentFunction(key);
		if (m_streamMask != 0) description.vertexDescriptor = describeVertices(key.vertices);
		for (uint32_t i = 0; i < MLPipelineKey::kColorTargets; i++) {
			if (key.colors[i] == MTLPixelFormatInvalid) continue;
			description.colorAttachments[i].pixelFormat = static_cast<MTLPixelFormat>(key.colors[i]);
			configureBlend(description.colorAttachments[i], key.blend);
		}
		description.depthAttachmentPixelFormat = static_cast<MTLPixelFormat>(key.depth);

		NSError* error = nil;
		MTLRenderPipelineReflection* reflection = nil;
		MLPipelineState pipeline;
		pipeline.state = [MLContext::current().device()
				newRenderPipelineStateWithDescriptor:description
											 options:MTLPipelineOptionBindingInfo
										  reflection:&reflection
											   error:&error];
		if (pipeline.state == nil) {
			throw std::runtime_error(
					"Metal pipeline " + m_name + ": " + error.localizedDescription.UTF8String);
		}
		pipeline.vertex = collectBindings(reflection.vertexBindings);
		pipeline.fragment = collectBindings(reflection.fragmentBindings);
		return m_pipelines.emplace(key, std::move(pipeline)).first->second;
	}
}

void MLShader::setPushConstants(const void* data, uint32_t size, uint32_t offset) {
	if (static_cast<uint64_t>(offset) + size > m_pushConstantSize) {
		throw std::out_of_range("setPushConstants exceeds the block size");
	}
	std::memcpy(m_pushConstants.data() + offset, data, size);
	m_pushConstantVersion = nextVersion();
}

void MLShader::swapFrom(Shader& other) {
	auto* metal = dynamic_cast<MLShader*>(&other);
	// Stages that do not fit together fail here, where a reload can still be
	// refused, rather than at the next draw.
	if (metal != nullptr) {
		for (const auto& entry : m_pipelines) metal->pipeline(entry.first);
	}
	Shader::swapFrom(other);
	if (metal == nullptr) return;
	std::swap(m_name, metal->m_name);
	std::swap(m_vertex, metal->m_vertex);
	std::swap(m_fragment, metal->m_fragment);
	std::swap(m_discarding, metal->m_discarding);
	std::swap(m_compute, metal->m_compute);
	std::swap(m_pipelines, metal->m_pipelines);
	std::swap(m_integerStreams, metal->m_integerStreams);
	std::swap(m_streamMask, metal->m_streamMask);
	std::swap(m_pushConstantSize, metal->m_pushConstantSize);
	std::swap(m_pushConstantBytes, metal->m_pushConstantBytes);
	std::swap(m_pushConstants, metal->m_pushConstants);
	std::swap(m_pushConstantVersion, metal->m_pushConstantVersion);
}

}  // namespace bird::metal
