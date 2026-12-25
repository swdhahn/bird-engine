#include "ShaderBaker.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <shaderc/shaderc.hpp>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross/spirv_glsl.hpp>
#include <spirv_cross/spirv_msl.hpp>
#include <unordered_map>
#include <vector>

#include "../renders/metal/MLSlots.h"

namespace bird::bake {

namespace {

using Words = std::vector<uint32_t>;

struct StageInfo {
	format::ShaderStageKind stage;
	shaderc_shader_kind kind;
};

const std::unordered_map<std::string, StageInfo>& stageTable() {
	static const std::unordered_map<std::string, StageInfo> table = {
		{".vert", {format::SHADER_STAGE_VERTEX, shaderc_vertex_shader}},
		{".frag", {format::SHADER_STAGE_FRAGMENT, shaderc_fragment_shader}},
		{".geom", {format::SHADER_STAGE_GEOMETRY, shaderc_geometry_shader}},
		{".comp", {format::SHADER_STAGE_COMPUTE, shaderc_compute_shader}},
		{".tesc",
		 {format::SHADER_STAGE_TESS_CONTROL, shaderc_tess_control_shader}},
		{".tese",
		 {format::SHADER_STAGE_TESS_EVALUATION,
		  shaderc_tess_evaluation_shader}}};
	return table;
}

const StageInfo& stageInfoFor(const std::string& path) {
	const std::string ext = std::filesystem::path(path).extension().string();
	auto it = stageTable().find(ext);
	if (it == stageTable().end()) {
		throw ShaderBakeError(path + ": unsupported shader extension '" + ext +
							  "'");
	}
	return it->second;
}

[[noreturn]] void fail(const std::string& path, const std::string& message) {
	throw ShaderBakeError(path + ": " + message);
}

bool readTextFile(const std::string& path, std::string& contents) {
	std::ifstream file(path, std::ios::binary);
	if (!file) return false;
	contents.assign(std::istreambuf_iterator<char>(file),
					std::istreambuf_iterator<char>());
	return true;
}

/**
 * Resolves `#include "file"` relative to the including file and records
 * every file it serves (transitively), so the bake can hash them.
 * Angle-bracket includes are rejected: there is no system include path.
 */
class TrackingIncluder : public shaderc::CompileOptions::IncluderInterface {
   public:
	explicit TrackingIncluder(std::vector<ShaderDependency>& dependencies)
		: m_dependencies(dependencies) {}

	shaderc_include_result* GetInclude(const char* requested,
									   shaderc_include_type type,
									   const char* requesting,
									   size_t /*depth*/) override {
		auto* result = new Result();
		const std::string resolved =
			(std::filesystem::path(requesting).parent_path() / requested)
				.lexically_normal()
				.generic_string();
		// glslang retries a failed "..." include as <...>, so a standard
		// request is either a genuine <...> or a missing quoted include.
		if (type == shaderc_include_type_standard) {
			return result->failure(
				std::filesystem::exists(resolved)
					? "#include <" + std::string(requested) +
						  "> is not supported; use quotes"
					: "cannot open include '" + resolved + "'");
		}
		result->name = resolved;
		if (!readTextFile(result->name, result->content)) {
			return result->failure("cannot open include '" + resolved + "'");
		}
		record(result->name, result->content);
		return result->success();
	}

	void ReleaseInclude(shaderc_include_result* data) override {
		delete static_cast<Result*>(data->user_data);
	}

   private:
	/** Owns the strings shaderc reads until ReleaseInclude. */
	struct Result {
		shaderc_include_result view{};
		std::string name;
		std::string content;

		shaderc_include_result* success() {
			view = {name.c_str(), name.size(), content.c_str(),
					content.size(), this};
			return &view;
		}
		shaderc_include_result* failure(std::string message) {
			name.clear();  // an empty name signals failure to shaderc
			content = std::move(message);
			return success();
		}
	};

	void record(const std::string& path, const std::string& content) {
		for (const ShaderDependency& existing : m_dependencies) {
			if (existing.path == path) return;	// included more than once
		}
		m_dependencies.push_back({path, hashShaderSource(content)});
	}

	std::vector<ShaderDependency>& m_dependencies;
};

Words compileToSpirv(const std::string& path, const std::string& source,
					 shaderc_shader_kind kind, shaderc_optimization_level optimization,
					 std::vector<ShaderDependency>& dependencies) {
	shaderc::Compiler compiler;
	shaderc::CompileOptions options;
	options.SetIncluder(std::make_unique<TrackingIncluder>(dependencies));
	options.SetTargetEnvironment(shaderc_target_env_vulkan,
								 shaderc_env_version_vulkan_1_0);
	options.SetOptimizationLevel(optimization);
	const auto result =
		compiler.CompileGlslToSpv(source, kind, path.c_str(), options);
	if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
		fail(path, "GLSL -> SPIR-V failed:\n" + result.GetErrorMessage());
	}
	return Words(result.cbegin(), result.cend());
}

void validateSpirv(const std::string& path, const Words& words) {
	spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
	std::string messages;
	tools.SetMessageConsumer([&](spv_message_level_t, const char*,
								 const spv_position_t&, const char* message) {
		messages += message;
		messages += '\n';
	});
	if (!tools.Validate(words)) {
		fail(path, "SPIR-V validation failed:\n" + messages);
	}
}

/**
 * Wraps main() of a vertex stage so that it maps OpenGL's clip depth, which
 * the engine's matrices produce, to Vulkan's.
 */
std::string withVulkanClipDepth(const std::string& source) {
	const size_t version = source.find("#version");
	const size_t lineEnd = version == std::string::npos ? version : source.find('\n', version);
	if (lineEnd == std::string::npos) return source;
	return source.substr(0, lineEnd + 1) + "#define main bird_main\n" +
		   source.substr(lineEnd + 1) +
		   "\n#undef main\n"
		   "void main() {\n"
		   "    bird_main();\n"
		   "    gl_Position.z = 0.5 * (gl_Position.z + gl_Position.w);\n"
		   "}\n";
}

format::ShaderDescriptorSet descriptorSetOf(format::ShaderResourceKind kind, uint32_t binding) {
	switch (kind) {
		case format::SHADER_RESOURCE_UNIFORM_BUFFER:
			return format::SHADER_SET_BLOCKS;
		case format::SHADER_RESOURCE_STORAGE_BUFFER:
			return format::SHADER_SET_STORAGE;
		default:
			return binding < format::SHADER_FIRST_ENGINE_SAMPLER
						   ? format::SHADER_SET_LOCAL_TEXTURES
						   : format::SHADER_SET_ENGINE_TEXTURES;
	}
}

/** Moves every resource of a module to its descriptorSetOf(). O(words). */
void assignDescriptorSets(Words& words) {
	std::unordered_map<uint32_t, uint32_t> sets;
	{
		const spirv_cross::Compiler compiler(words);
		const auto resources = compiler.get_shader_resources();
		const auto assign = [&](const auto& list, format::ShaderResourceKind kind) {
			for (const auto& resource : list) {
				sets[resource.id] = descriptorSetOf(
						kind, compiler.get_decoration(resource.id, spv::DecorationBinding));
			}
		};
		assign(resources.uniform_buffers, format::SHADER_RESOURCE_UNIFORM_BUFFER);
		assign(resources.sampled_images, format::SHADER_RESOURCE_SAMPLER);
		assign(resources.storage_buffers, format::SHADER_RESOURCE_STORAGE_BUFFER);
		assign(resources.storage_images, format::SHADER_RESOURCE_STORAGE_BUFFER);
	}
	constexpr size_t kHeaderWords = 5;
	for (size_t at = kHeaderWords; at < words.size(); at += words[at] >> 16) {
		// OpDecorate %target DescriptorSet <set>
		if ((words[at] & 0xFFFF) != spv::OpDecorate ||
				words[at + 2] != spv::DecorationDescriptorSet) {
			continue;
		}
		const auto found = sets.find(words[at + 1]);
		if (found != sets.end()) words[at + 3] = found->second;
	}
}

/** Compiles the variant the Vulkan backend runs; see FormatHeaders.h. */
Words compileForVulkan(const std::string& path, const std::string& source, const StageInfo& info) {
	std::vector<ShaderDependency> alreadyRecorded;
	Words words = compileToSpirv(path,
			info.stage == format::SHADER_STAGE_VERTEX ? withVulkanClipDepth(source) : source,
			info.kind, shaderc_optimization_level_performance, alreadyRecorded);
	assignDescriptorSets(words);
	validateSpirv(path, words);
	return words;
}

/** One GLSL dialect emitted for the OpenGL family of backends. */
struct GlslDialect {
	format::ShaderTarget target;
	uint32_t version;
	bool es;
	const char* label;
};

/** Every GLSL variant a bake produces, in emission order. */
constexpr GlslDialect kGlslDialects[] = {
	{format::SHADER_TARGET_GLSL_460, 460, false, "GLSL 460"},
	{format::SHADER_TARGET_GLSL_410, 410, false, "GLSL 410"},
	{format::SHADER_TARGET_GLSL_ES_300, 300, true, "GLSL ES 300"},
};

/** @return true when the dialect cannot express layout(binding). */
bool lacksBindingQualifiers(const GlslDialect& dialect) {
	return dialect.es ? dialect.version < 310 : dialect.version < 420;
}

/**
 * @return true when the dialect cannot place stage-to-stage varyings by
 *         location, so vertex outputs and fragment inputs pair by name.
 */
bool matchesVaryingsByName(const GlslDialect& dialect) {
	return dialect.es && dialect.version < 310;
}

/**
 * Syntax-checks generated GLSL by compiling it for OpenGL (discarded).
 * glslang only emits SPIR-V for ES 310 and newer, so an ES 300 variant is
 * checked as ES 310: this catches type and syntax errors; limits specific
 * to ES 3.0 are caught by the driver at link time.
 */
void validateGlsl(const std::string& path, const std::string& glsl,
				  shaderc_shader_kind kind, const GlslDialect& dialect) {
	std::string checked = glsl;
	if (dialect.es && dialect.version < 310) {
		const std::string header = "#version " +
								   std::to_string(dialect.version) + " es";
		if (checked.rfind(header, 0) != 0) {
			fail(path, std::string("generated ") + dialect.label +
						   " lacks its version header");
		}
		checked.replace(0, header.size(), "#version 310 es");
	}
	shaderc::Compiler compiler;
	shaderc::CompileOptions options;
	options.SetTargetEnvironment(shaderc_target_env_opengl,
								 shaderc_env_version_opengl_4_5);
	options.SetAutoMapLocations(true);
	options.SetAutoBindUniforms(true);
	const auto result =
		compiler.CompileGlslToSpv(checked, kind, path.c_str(), options);
	if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
		fail(path, std::string("generated ") + dialect.label +
					   " is invalid:\n" + result.GetErrorMessage() +
					   "\n--- generated ---\n" + glsl);
	}
}

uint32_t requireBinding(const std::string& path,
						const spirv_cross::Compiler& compiler,
						const spirv_cross::Resource& resource) {
	if (!compiler.has_decoration(resource.id, spv::DecorationBinding)) {
		fail(path, "'" + resource.name + "' needs an explicit binding");
	}
	if (compiler.get_decoration(resource.id, spv::DecorationDescriptorSet) !=
		0) {
		fail(path, "'" + resource.name + "' must use descriptor set 0");
	}
	return compiler.get_decoration(resource.id, spv::DecorationBinding);
}

void requireLocations(const std::string& path,
					  const spirv_cross::Compiler& compiler,
					  const spirv_cross::SmallVector<spirv_cross::Resource>&
						  variables) {
	for (const auto& variable : variables) {
		if (!compiler.has_decoration(variable.id, spv::DecorationLocation)) {
			fail(path, "'" + variable.name + "' needs an explicit location");
		}
	}
}

format::ShaderSamplerType samplerTypeOf(const spirv_cross::SPIRType& type) {
	if (type.image.arrayed || type.image.ms) return format::SHADER_SAMPLER_OTHER;
	switch (type.image.dim) {
		case spv::Dim2D:
			return type.image.depth ? format::SHADER_SAMPLER_2D_SHADOW : format::SHADER_SAMPLER_2D;
		case spv::Dim3D:
			return format::SHADER_SAMPLER_3D;
		case spv::DimCube:
			return type.image.depth ? format::SHADER_SAMPLER_OTHER : format::SHADER_SAMPLER_CUBE;
		default:
			return format::SHADER_SAMPLER_OTHER;
	}
}

format::PushConstantType pushConstantTypeOf(const std::string& path,
											const std::string& name,
											const spirv_cross::SPIRType& type,
											uint32_t matrixStride) {
	using Base = spirv_cross::SPIRType::BaseType;
	if (!type.array.empty() || type.basetype == Base::Struct) {
		fail(path, "push constant '" + name +
					   "' must be a scalar, vector, mat3 or mat4 (no arrays "
					   "or structs)");
	}
	if (type.columns > 1) {
		if (type.basetype != Base::Float || type.vecsize != type.columns ||
			(type.columns != 3 && type.columns != 4) || matrixStride != 16) {
			fail(path, "push constant '" + name +
						   "' must be mat3 or mat4 with column-major layout");
		}
		return type.columns == 3 ? format::PUSH_CONSTANT_MAT3
								 : format::PUSH_CONSTANT_MAT4;
	}
	int base = 0;
	switch (type.basetype) {
		case Base::Float:
			base = format::PUSH_CONSTANT_FLOAT;
			break;
		case Base::Int:
			base = format::PUSH_CONSTANT_INT;
			break;
		case Base::UInt:
			base = format::PUSH_CONSTANT_UINT;
			break;
		default:
			fail(path, "push constant '" + name +
						   "' must be float, int or uint based");
	}
	return static_cast<format::PushConstantType>(base + type.vecsize - 1);
}

/** Interface facts gathered once from the SPIR-V module. */
struct Reflection {
	struct Bound {
		spirv_cross::ID id;
		spirv_cross::TypeID typeId;
		format::ShaderResourceKind kind;
		uint32_t binding;
		format::ShaderSamplerType samplerType;
		uint32_t blockSize;
	};
	std::vector<Bound> bound;
	std::vector<ShaderVertexInput> vertexInputs;
	uint32_t fragmentOutputCount = 0;
	bool hasPushConstants = false;
	spirv_cross::ID pushConstantId = 0;
	spirv_cross::TypeID pushConstantTypeId = 0;
	uint32_t pushConstantSize = 0;
	std::vector<std::pair<uint32_t, format::PushConstantType>> members;
};

Reflection reflect(const std::string& path, const Words& words,
				   format::ShaderStageKind stage) {
	spirv_cross::Compiler compiler(words);
	const auto resources = compiler.get_shader_resources();
	Reflection reflection;

	// Compute runs only on OpenGL 4.6, Vulkan and Metal, so it may use storage.
	const bool compute = stage == format::SHADER_STAGE_COMPUTE;
	if ((!compute && (!resources.storage_buffers.empty() || !resources.storage_images.empty())) ||
			!resources.separate_images.empty() || !resources.separate_samplers.empty() ||
			!resources.subpass_inputs.empty()) {
		fail(path,
				"only uniform blocks, combined samplers and push constants are "
				"supported (and storage buffers and images in compute shaders)");
	}
	// Not listed as resources: every dialect with images binds them itself.
	for (const auto& image : resources.storage_images) requireBinding(path, compiler, image);
	for (const auto& buffer : resources.storage_buffers) {
		reflection.bound.push_back({buffer.id, buffer.base_type_id,
									format::SHADER_RESOURCE_STORAGE_BUFFER,
									requireBinding(path, compiler, buffer),
									format::SHADER_SAMPLER_NONE, 0});
	}
	for (const auto& ubo : resources.uniform_buffers) {
		reflection.bound.push_back({ubo.id, ubo.base_type_id,
									format::SHADER_RESOURCE_UNIFORM_BUFFER,
									requireBinding(path, compiler, ubo),
									format::SHADER_SAMPLER_NONE,
									static_cast<uint32_t>(compiler.get_declared_struct_size(
											compiler.get_type(ubo.base_type_id)))});
	}
	for (const auto& sampler : resources.sampled_images) {
		reflection.bound.push_back({sampler.id, sampler.base_type_id,
									format::SHADER_RESOURCE_SAMPLER,
									requireBinding(path, compiler, sampler),
									samplerTypeOf(compiler.get_type(sampler.base_type_id)), 0});
	}
	if (stage != format::SHADER_STAGE_VERTEX) {
		requireLocations(path, compiler, resources.stage_inputs);
	} else {
		for (const auto& input : resources.stage_inputs) {
			reflection.vertexInputs.push_back(
					{compiler.get_decoration(input.id, spv::DecorationLocation),
							pushConstantTypeOf(
									path, input.name, compiler.get_type(input.type_id), 0)});
		}
		std::sort(reflection.vertexInputs.begin(), reflection.vertexInputs.end(),
				[](const auto& a, const auto& b) { return a.location < b.location; });
	}
	if (stage != format::SHADER_STAGE_FRAGMENT) {
		requireLocations(path, compiler, resources.stage_outputs);
	} else {
		reflection.fragmentOutputCount = static_cast<uint32_t>(resources.stage_outputs.size());
	}

	if (resources.push_constant_buffers.size() > 1) {
		fail(path, "at most one push_constant block is allowed per stage");
	}
	if (!resources.push_constant_buffers.empty()) {
		const auto& block = resources.push_constant_buffers.front();
		const auto& type = compiler.get_type(block.base_type_id);
		reflection.hasPushConstants = true;
		reflection.pushConstantId = block.id;
		reflection.pushConstantTypeId = block.base_type_id;
		reflection.pushConstantSize =
			static_cast<uint32_t>(compiler.get_declared_struct_size(type));
		if (reflection.pushConstantSize > kMaxPushConstantBytes) {
			fail(path, "push constant block is " +
						   std::to_string(reflection.pushConstantSize) +
						   " bytes; the limit is " +
						   std::to_string(kMaxPushConstantBytes));
		}
		for (uint32_t i = 0; i < type.member_types.size(); i++) {
			const std::string memberName =
				compiler.get_member_name(block.base_type_id, i);
			// get_member_decoration(MatrixStride) only reports presence in
			// this SPIRV-Cross version; the typed accessor returns the value.
			const uint32_t stride =
				compiler.get_type(type.member_types[i]).columns > 1
					? compiler.type_struct_member_matrix_stride(type, i)
					: 0;
			reflection.members.emplace_back(
				compiler.type_struct_member_offset(type, i),
				pushConstantTypeOf(path, memberName,
								   compiler.get_type(type.member_types[i]),
								   stride));
		}
	}
	return reflection;
}

/**
 * Renames vertex outputs or fragment inputs to a name derived from their
 * location, so that dialects pairing varyings by name still link.
 */
void nameVaryingsByLocation(spirv_cross::CompilerGLSL& compiler,
							format::ShaderStageKind stage) {
	const auto resources = compiler.get_shader_resources();
	const auto* varyings = stage == format::SHADER_STAGE_VERTEX
							   ? &resources.stage_outputs
						   : stage == format::SHADER_STAGE_FRAGMENT
							   ? &resources.stage_inputs
							   : nullptr;
	if (varyings == nullptr) return;
	for (const auto& varying : *varyings) {
		const uint32_t location =
			compiler.get_decoration(varying.id, spv::DecorationLocation);
		compiler.set_name(varying.id,
						  "bird_varying_" + std::to_string(location));
	}
}

/**
 * Cross-compiles SPIR-V to one GLSL dialect. Where layout(binding) does not
 * exist, bindings are omitted and recorded for the runtime instead.
 */
std::string emitGlsl(spirv_cross::CompilerGLSL& compiler,
					 const GlslDialect& dialect, const Reflection& reflection,
					 format::ShaderStageKind stage) {
	spirv_cross::CompilerGLSL::Options options;
	options.version = dialect.version;
	options.es = dialect.es;
	options.vulkan_semantics = false;
	options.enable_420pack_extension = false;
	if (dialect.es) {
		// Desktop variants compute at full precision; match them.
		options.fragment.default_float_precision =
			spirv_cross::CompilerGLSL::Options::Highp;
		options.fragment.default_int_precision =
			spirv_cross::CompilerGLSL::Options::Highp;
	}
	compiler.set_common_options(options);
	if (reflection.hasPushConstants &&
		compiler.get_name(reflection.pushConstantId).empty()) {
		// Stable, stage-independent name so vert and frag link as one.
		compiler.set_name(reflection.pushConstantId, "pushConstants");
	}
	if (lacksBindingQualifiers(dialect)) {
		for (const auto& bound : reflection.bound) {
			compiler.unset_decoration(bound.id, spv::DecorationBinding);
		}
	}
	if (matchesVaryingsByName(dialect)) {
		nameVaryingsByLocation(compiler, stage);
	}
	return compiler.compile();
}

/** @return true for the stages Metal pipelines are built from. */
bool hasMslVariant(format::ShaderStageKind stage) {
	return stage == format::SHADER_STAGE_VERTEX || stage == format::SHADER_STAGE_FRAGMENT ||
		   stage == format::SHADER_STAGE_COMPUTE;
}

uint32_t requireSlot(const std::string& path, uint32_t binding, uint32_t count, const char* what) {
	if (binding >= count) {
		fail(path, std::string(what) + " binding " + std::to_string(binding) +
						   " exceeds the limit of " + std::to_string(count) + " on Metal");
	}
	return binding;
}

/**
 * Cross-compiles SPIR-V to Metal source with every resource in the slot that
 * renders/metal/MLSlots.h gives its binding.
 *
 * Vertex stages keep OpenGL's conventions: depth is remapped from -1..1 to
 * Metal's 0..1, and y is flipped so that row 0 of a render target is the
 * bottom of the picture. Every matrix, viewport and screen-space
 * reconstruction written for OpenGL then holds unchanged. The flip turns
 * front faces clockwise.
 */
std::string emitMsl(
		const std::string& path, const Words& spirv, const Reflection& reflection) {
	namespace slots = metal::slots;
	spirv_cross::CompilerMSL compiler(spirv);
	spirv_cross::CompilerMSL::Options options;
	options.platform = spirv_cross::CompilerMSL::Options::macOS;
	options.set_msl_version(2, 3);
	compiler.set_msl_options(options);

	spirv_cross::CompilerGLSL::Options common;
	common.vertex.fixup_clipspace = true;
	common.vertex.flip_vert_y = true;
	compiler.set_common_options(common);

	spirv_cross::MSLResourceBinding slot;
	slot.stage = compiler.get_execution_model();
	const auto place = [&](uint32_t set, uint32_t binding, uint32_t buffer) {
		slot.desc_set = set;
		slot.binding = binding;
		slot.msl_buffer = buffer;
		slot.msl_texture = binding;
		slot.msl_sampler = binding;
		compiler.add_msl_resource_binding(slot);
	};
	std::array<bool, slots::kStreams> storage{};
	for (const auto& bound : reflection.bound) {
		if (bound.kind != format::SHADER_RESOURCE_STORAGE_BUFFER) continue;
		requireSlot(path, bound.binding, slots::kStreams, "storage buffer");
		storage[bound.binding] = true;
		place(0, bound.binding, slots::kFirstStream + bound.binding);
	}
	for (const auto& bound : reflection.bound) {
		if (bound.kind == format::SHADER_RESOURCE_STORAGE_BUFFER) continue;
		const bool block = bound.kind == format::SHADER_RESOURCE_UNIFORM_BUFFER;
		requireSlot(path, bound.binding, block ? slots::kUniformBlocks : slots::kTextures,
				block ? "uniform block" : "sampler");
		if (bound.binding < storage.size() && storage[bound.binding]) {
			fail(path, "a storage buffer shares binding " + std::to_string(bound.binding) +
							   " with another resource, which Metal cannot place");
		}
		// A block and a sampler may share a binding: they share the entry.
		place(0, bound.binding, bound.binding);
	}
	for (const auto& image : compiler.get_shader_resources().storage_images) {
		const uint32_t binding = compiler.get_decoration(image.id, spv::DecorationBinding);
		for (const auto& bound : reflection.bound) {
			if (bound.binding != binding) continue;
			fail(path, "a storage image shares binding " + std::to_string(binding) +
							   " with another resource, which Metal cannot place");
		}
		slot.desc_set = 0;
		slot.binding = binding;
		slot.msl_texture = slots::kFirstStorageImage + binding;
		compiler.add_msl_resource_binding(slot);
	}
	place(spirv_cross::kPushConstDescSet, spirv_cross::kPushConstBinding, slots::kPushConstants);
	try {
		return compiler.compile();
	} catch (const spirv_cross::CompilerError& error) {
		fail(path, std::string("SPIR-V -> MSL failed: ") + error.what());
	}
}

std::vector<uint8_t> toBytes(const Words& words) {
	const auto* begin = reinterpret_cast<const uint8_t*>(words.data());
	return std::vector<uint8_t>(begin, begin + words.size() * sizeof(uint32_t));
}

std::vector<uint8_t> toBytes(const std::string& text) {
	return std::vector<uint8_t>(text.begin(), text.end());
}

}  // namespace

format::ShaderStageKind stageFromPath(const std::string& path) {
	return stageInfoFor(path).stage;
}

ShaderBinary bakeShader(const std::string& path, const std::string& source) {
	const StageInfo& info = stageInfoFor(path);
	std::vector<ShaderDependency> dependencies;
	// Unoptimized, so that names survive for reflection and the GLSL variants.
	const Words spirv = compileToSpirv(
			path, source, info.kind, shaderc_optimization_level_zero, dependencies);
	validateSpirv(path, spirv);
	const Reflection reflection = reflect(path, spirv, info.stage);

	ShaderBinary binary;
	binary.stage = info.stage;
	binary.sourceHash = hashShaderSource(source);
	binary.dependencies = std::move(dependencies);
	binary.variants[format::SHADER_TARGET_SPIRV] = toBytes(compileForVulkan(path, source, info));

	// One compiler also names resources for the runtime; every dialect
	// shares those names because each compiles the same SPIR-V module.
	// The older dialects have no compute stage.
	const bool compute = info.stage == format::SHADER_STAGE_COMPUTE;
	const format::ShaderTarget namingTarget =
			compute ? format::SHADER_TARGET_GLSL_460 : format::SHADER_TARGET_GLSL_410;
	spirv_cross::CompilerGLSL named(spirv);
	for (const GlslDialect& dialect : kGlslDialects) {
		if (compute && dialect.target != namingTarget) continue;
		std::string text;
		if (dialect.target == namingTarget) {
			text = emitGlsl(named, dialect, reflection, info.stage);
		} else {
			spirv_cross::CompilerGLSL compiler(spirv);
			text = emitGlsl(compiler, dialect, reflection, info.stage);
		}
		validateGlsl(path, text, info.kind, dialect);
		binary.variants[dialect.target] = toBytes(text);
	}

	if (hasMslVariant(info.stage)) {
		binary.variants[format::SHADER_TARGET_MSL] =
				toBytes(emitMsl(path, spirv, reflection));
	}

	// Names are read back after compile(), so they match the emitted text.
	for (const auto& bound : reflection.bound) {
		const std::string name = bound.kind == format::SHADER_RESOURCE_SAMPLER
										 ? named.get_name(bound.id)
										 : named.get_remapped_declared_block_name(bound.id);
		binary.resources.push_back({bound.kind, bound.binding, name,
				descriptorSetOf(bound.kind, bound.binding), bound.samplerType, bound.blockSize});
	}
	binary.vertexInputs = reflection.vertexInputs;
	binary.fragmentOutputCount = reflection.fragmentOutputCount;
	if (reflection.hasPushConstants) {
		binary.pushConstantSize = reflection.pushConstantSize;
		const std::string instance = named.get_name(reflection.pushConstantId);
		for (uint32_t i = 0; i < reflection.members.size(); i++) {
			binary.pushConstants.push_back(
					{instance + "." + named.get_member_name(reflection.pushConstantTypeId, i),
							reflection.members[i].first, reflection.members[i].second});
		}
	}
	return binary;
}

bool needsShaderBake(const std::string& path, const std::string& source) {
	ShaderBinary baked;
	try {
		baked = readShaderBinaryFile(path + ".bird");
	} catch (const ShaderBinaryError&) {
		return true;  // missing, truncated or from an older format version
	}
	if (baked.sourceHash != hashShaderSource(source)) {
		return true;
	}
	// Any included file that changed or disappeared invalidates the bake.
	for (const ShaderDependency& dependency : baked.dependencies) {
		std::string contents;
		if (!readTextFile(dependency.path, contents) ||
			hashShaderSource(contents) != dependency.contentHash) {
			return true;
		}
	}
	return false;
}

}  // namespace bird::bake
