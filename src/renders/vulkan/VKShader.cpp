#include "VKShader.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "../generic/ShaderStages.h"
#include "VKContext.h"

namespace bird::vk {

namespace {

VkShaderStageFlagBits stageBit(format::ShaderStageKind stage) {
	switch (stage) {
		case format::SHADER_STAGE_VERTEX:
			return VK_SHADER_STAGE_VERTEX_BIT;
		case format::SHADER_STAGE_FRAGMENT:
			return VK_SHADER_STAGE_FRAGMENT_BIT;
		case format::SHADER_STAGE_COMPUTE:
			return VK_SHADER_STAGE_COMPUTE_BIT;
		default:
			throw std::runtime_error("VKShader: geometry stages are not supported");
	}
}

}  // namespace

VKShader::VKShader(const std::vector<std::pair<std::string, ShaderPipeline>>& stages)
	: m_device(VKContext::current().device()), m_id(nextUniqueId()) {
	for (const ShaderBinary& binary : loadShaderStages(stages)) {
		// The byte vector's allocation is aligned for any fundamental type.
		const std::vector<uint8_t>& code = binary.variant(format::SHADER_TARGET_SPIRV);
		VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
		info.codeSize = code.size();
		info.pCode = reinterpret_cast<const uint32_t*>(code.data());
		Stage stage{stageBit(binary.stage), VK_NULL_HANDLE};
		check(vkCreateShaderModule(m_device->handle(), &info, nullptr, &stage.module),
				"vkCreateShaderModule");
		m_stages.push_back(stage);
		m_pushConstantSize = std::max(m_pushConstantSize, binary.pushConstantSize);
		if (binary.stage == format::SHADER_STAGE_VERTEX) m_vertexInputs = binary.vertexInputs;
		m_colorOutputCount = std::max(m_colorOutputCount, binary.fragmentOutputCount);
	}
	for (const ShaderVertexInput& input : m_vertexInputs) {
		m_vertexInputMask |= 1u << input.location;
	}
}

VKShader::~VKShader() {
	release();
}

void VKShader::release() {
	if (VKContext* context = VKContext::find()) context->pipelines().forget(m_id);
	VKDevice* device = m_device.get();
	device->retire([device, stages = m_stages] {
		for (const Stage& stage : stages) {
			vkDestroyShaderModule(device->handle(), stage.module, nullptr);
		}
	});
}

void VKShader::setPushConstants(const void* data, uint32_t size, uint32_t offset) {
	if (offset > m_pushConstantSize || size > m_pushConstantSize - offset) {
		throw std::out_of_range("VKShader::setPushConstants: range exceeds the block");
	}
	std::memcpy(m_pushConstants.data() + offset, data, size);
}

void VKShader::swapFrom(Shader& other) {
	auto* shader = dynamic_cast<VKShader*>(&other);
	if (shader == nullptr) {
		throw std::invalid_argument("VKShader::swapFrom: not a Vulkan shader");
	}
	std::swap(m_stages, shader->m_stages);
	std::swap(m_id, shader->m_id);
	std::swap(m_vertexInputs, shader->m_vertexInputs);
	std::swap(m_vertexInputMask, shader->m_vertexInputMask);
	std::swap(m_colorOutputCount, shader->m_colorOutputCount);
	std::swap(m_pushConstantSize, shader->m_pushConstantSize);
	std::swap(m_pushConstants, shader->m_pushConstants);
}

}  // namespace bird::vk
