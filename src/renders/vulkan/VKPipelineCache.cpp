#include "VKPipelineCache.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>

#include "../../diagnostics/Profiler.h"

namespace bird::vk {

namespace {

VkPipelineColorBlendAttachmentState blendState(VKBlend blend) {
	VkPipelineColorBlendAttachmentState state{};
	state.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
						   VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	if (blend == VKBlend::None) return state;
	state.blendEnable = VK_TRUE;
	VkBlendFactor source = VK_BLEND_FACTOR_ONE;
	VkBlendFactor target = VK_BLEND_FACTOR_ONE;
	if (blend == VKBlend::Alpha) {
		source = VK_BLEND_FACTOR_SRC_ALPHA;
		target = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	} else if (blend == VKBlend::AdditiveAlpha) {
		source = VK_BLEND_FACTOR_SRC_ALPHA;
	} else if (blend == VKBlend::Fog) {
		target = VK_BLEND_FACTOR_SRC_ALPHA;
	}
	state.srcColorBlendFactor = state.srcAlphaBlendFactor = source;
	state.dstColorBlendFactor = state.dstAlphaBlendFactor = target;
	return state;
}

VkCullModeFlags cullMode(VKCull cull) {
	switch (cull) {
		case VKCull::Back:
			return VK_CULL_MODE_BACK_BIT;
		case VKCull::Front:
			return VK_CULL_MODE_FRONT_BIT;
		default:
			return VK_CULL_MODE_NONE;
	}
}

VkCompareOp compareOp(VKDepthFunc function) {
	switch (function) {
		case VKDepthFunc::Less:
			return VK_COMPARE_OP_LESS;
		case VKDepthFunc::LessEqual:
			return VK_COMPARE_OP_LESS_OR_EQUAL;
		case VKDepthFunc::Greater:
			return VK_COMPARE_OP_GREATER;
		default:
			return VK_COMPARE_OP_ALWAYS;
	}
}

VkVertexInputAttributeDescription defaultAttribute(const ShaderVertexInput& input) {
	constexpr uint32_t kIntegersOffset = 4 * sizeof(float);
	if (input.type < format::PUSH_CONSTANT_INT) {
		return {input.location, kDefaultAttributeBinding, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
	}
	const bool isSigned = input.type < format::PUSH_CONSTANT_UINT;
	return {input.location, kDefaultAttributeBinding,
			isSigned ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT, kIntegersOffset};
}

/** The layout, plus the default buffer for each attribute it lacks. */
struct VertexInput {
	std::vector<VkVertexInputBindingDescription> bindings;
	std::vector<VkVertexInputAttributeDescription> attributes;

	VertexInput(const VKVertexLayout& layout, const std::vector<ShaderVertexInput>& inputs)
		: bindings(layout.bindings) {
		bool usesDefault = false;
		for (const ShaderVertexInput& input : inputs) {
			const VkVertexInputAttributeDescription* source = nullptr;
			for (const auto& attribute : layout.attributes) {
				if (attribute.location == input.location) source = &attribute;
			}
			if (source) {
				attributes.push_back(*source);
				continue;
			}
			attributes.push_back(defaultAttribute(input));
			usesDefault = true;
		}
		if (usesDefault) {
			// Stride 0: every vertex reads the same element.
			bindings.push_back({kDefaultAttributeBinding, 0, VK_VERTEX_INPUT_RATE_VERTEX});
		}
	}
};

std::vector<VkPipelineShaderStageCreateInfo> stageInfos(const VKShader& shader) {
	std::vector<VkPipelineShaderStageCreateInfo> infos;
	for (const VKShader::Stage& stage : shader.stages()) {
		VkPipelineShaderStageCreateInfo& info = infos.emplace_back();
		info = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
		info.stage = stage.stage;
		info.module = stage.module;
		info.pName = "main";
	}
	return infos;
}

}  // namespace

VKPipelineKey::VKPipelineKey(uint64_t shader, uint64_t vertexLayout, const VKRenderState& state,
		const VKTargetFormats& targets)
	: shader(shader), vertexLayout(vertexLayout), state(state.packed()) {
	// The core formats all have numbers below 256.
	formats = static_cast<uint64_t>(targets.depth) & 0xFF;
	for (uint32_t i = 0; i < targets.colorCount; i++) {
		formats |= (static_cast<uint64_t>(targets.colors[i]) & 0xFF) << (8 * (i + 1));
	}
}

size_t VKPipelineKeyHash::operator()(const VKPipelineKey& key) const {
	uint64_t hash = 0xcbf29ce484222325ull;
	for (const uint64_t word :
			{key.shader, key.vertexLayout, key.formats, static_cast<uint64_t>(key.state)}) {
		hash = (hash ^ word) * 0x100000001b3ull;
	}
	return static_cast<size_t>(hash ^ (hash >> 32));
}

VKPipelineCache::VKPipelineCache(
		std::shared_ptr<VKDevice> device, VkPipelineLayout layout, std::string file)
	: m_device(std::move(device)), m_layout(layout), m_file(std::move(file)) {
	// Drivers ignore data that another driver or GPU wrote.
	const std::vector<char> saved = readFile();
	VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
	info.initialDataSize = saved.size();
	info.pInitialData = saved.data();
	check(vkCreatePipelineCache(m_device->handle(), &info, nullptr, &m_driverCache),
			"vkCreatePipelineCache");
}

VKPipelineCache::~VKPipelineCache() {
	save();
	std::vector<VkPipeline> pipelines;
	for (const auto& [key, pipeline] : m_pipelines) pipelines.push_back(pipeline);
	VKDevice* device = m_device.get();
	device->retire([device, pipelines, cache = m_driverCache] {
		for (const VkPipeline pipeline : pipelines) {
			vkDestroyPipeline(device->handle(), pipeline, nullptr);
		}
		vkDestroyPipelineCache(device->handle(), cache, nullptr);
	});
}

std::vector<char> VKPipelineCache::readFile() const {
	if (m_file.empty()) return {};
	std::ifstream stream(m_file, std::ios::binary);
	return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void VKPipelineCache::save() const {
	if (m_file.empty()) return;
	size_t size = 0;
	vkGetPipelineCacheData(m_device->handle(), m_driverCache, &size, nullptr);
	std::vector<char> data(size);
	if (vkGetPipelineCacheData(m_device->handle(), m_driverCache, &size, data.data()) < 0) return;
	std::error_code ignored;
	std::filesystem::create_directories(std::filesystem::path(m_file).parent_path(), ignored);
	// Renamed into place, so that a second copy of the game reads whole files.
	const std::string partial = m_file + "." + std::to_string(std::random_device{}());
	{
		std::ofstream stream(partial, std::ios::binary);
		stream.write(data.data(), static_cast<std::streamsize>(size));
		if (!stream) return;
	}
	std::filesystem::rename(partial, m_file, ignored);
}

VkPipeline VKPipelineCache::graphics(const VKShader& shader, const VKVertexLayout& vertexLayout,
		const VKRenderState& state, const VKTargetFormats& formats) {
	const VKPipelineKey key(shader.id(), vertexLayout.id, state, formats);
	std::lock_guard<std::mutex> lock(m_mutex);
	VkPipeline& pipeline = m_pipelines[key];
	if (!pipeline) pipeline = createGraphics(shader, vertexLayout, state, formats);
	return pipeline;
}

VkPipeline VKPipelineCache::createGraphics(const VKShader& shader,
		const VKVertexLayout& vertexLayout, const VKRenderState& state,
		const VKTargetFormats& formats) const {
	PROFILE_SCOPE("CreatePipeline");
	const std::vector<VkPipelineShaderStageCreateInfo> stages = stageInfos(shader);
	const VertexInput input(vertexLayout, shader.vertexInputs());
	VkPipelineVertexInputStateCreateInfo vertexInput{
			VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(input.bindings.size());
	vertexInput.pVertexBindingDescriptions = input.bindings.data();
	vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(input.attributes.size());
	vertexInput.pVertexAttributeDescriptions = input.attributes.data();

	VkPipelineInputAssemblyStateCreateInfo assembly{
			VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	assembly.topology = state.topology == VKTopology::Lines
								? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
								: VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo viewport{
			VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	viewport.viewportCount = 1;
	viewport.scissorCount = 1;

	VkPipelineRasterizationStateCreateInfo raster{
			VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.depthClampEnable = state.depthClamp;
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = cullMode(state.cull);
	// Images keep OpenGL's row order, whose y axis points the other way.
	raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
	raster.depthBiasEnable = state.depthBias;
	raster.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo multisample{
			VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

	VkPipelineDepthStencilStateCreateInfo depth{
			VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	depth.depthTestEnable = state.depthTest;
	depth.depthWriteEnable = state.depthTest && state.depthWrite;
	depth.depthCompareOp = compareOp(state.depthFunc);

	std::array<VkPipelineColorBlendAttachmentState, VKTargetFormats::kMaxColors> attachments{};
	for (uint32_t i = 0; i < formats.colorCount; i++) {
		// Attachments the program does not write keep their contents.
		if (i < shader.colorOutputCount()) attachments[i] = blendState(state.blend);
	}
	VkPipelineColorBlendStateCreateInfo blend{
			VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	blend.attachmentCount = formats.colorCount;
	blend.pAttachments = attachments.data();

	const VkDynamicState dynamicStates[] = {
			VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS};
	VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
	dynamic.dynamicStateCount = 3;
	dynamic.pDynamicStates = dynamicStates;
	VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	rendering.colorAttachmentCount = formats.colorCount;
	rendering.pColorAttachmentFormats = formats.colors.data();
	rendering.depthAttachmentFormat = formats.depth;

	VkGraphicsPipelineCreateInfo info{
			VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
	info.stageCount = static_cast<uint32_t>(stages.size());
	info.pStages = stages.data();
	info.pVertexInputState = &vertexInput;
	info.pInputAssemblyState = &assembly;
	info.pViewportState = &viewport;
	info.pRasterizationState = &raster;
	info.pMultisampleState = &multisample;
	info.pDepthStencilState = &depth;
	info.pColorBlendState = &blend;
	info.pDynamicState = &dynamic;
	info.layout = m_layout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	check(vkCreateGraphicsPipelines(
				  m_device->handle(), m_driverCache, 1, &info, nullptr, &pipeline),
			"vkCreateGraphicsPipelines");
	return pipeline;
}

VkPipeline VKPipelineCache::compute(const VKShader& shader) {
	VKPipelineKey key;
	key.shader = shader.id();
	std::lock_guard<std::mutex> lock(m_mutex);
	VkPipeline& pipeline = m_pipelines[key];
	if (pipeline) return pipeline;
	VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
	info.stage = stageInfos(shader).front();
	info.layout = m_layout;
	check(vkCreateComputePipelines(m_device->handle(), m_driverCache, 1, &info, nullptr, &pipeline),
			"vkCreateComputePipelines");
	return pipeline;
}

void VKPipelineCache::forget(uint64_t shader) {
	std::lock_guard<std::mutex> lock(m_mutex);
	VKDevice* device = m_device.get();
	for (auto it = m_pipelines.begin(); it != m_pipelines.end();) {
		if (it->first.shader != shader) {
			++it;
			continue;
		}
		device->retire([device, pipeline = it->second] {
			vkDestroyPipeline(device->handle(), pipeline, nullptr);
		});
		it = m_pipelines.erase(it);
	}
}

}  // namespace bird::vk
