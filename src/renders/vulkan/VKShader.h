#ifndef BIRD_VK_SHADER_H
#define BIRD_VK_SHADER_H

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../generic/Shader.h"
#include "../generic/ShaderBinary.h"
#include "VKDescriptors.h"

namespace bird::vk {

/** A linked program: its shader modules and what they read and write. */
class VKShader : public Shader {
   public:
	/**
	 * @param stages Source paths and stages; each loads <path>.bird.
	 * @throws ShaderBinaryError when a .bird is missing or invalid.
	 * @throws std::runtime_error for a stage the backend does not run.
	 */
	explicit VKShader(const std::vector<std::pair<std::string, ShaderPipeline>>& stages);
	~VKShader() override;

	/** Values the next VKCommands::bindProgram() of this program starts with. */
	void setPushConstants(const void* data, uint32_t size, uint32_t offset = 0) override;
	void swapFrom(Shader& other) override;

	struct Stage {
		VkShaderStageFlagBits stage;
		VkShaderModule module;
	};
	const std::vector<Stage>& stages() const {
		return m_stages;
	}
	/** Identifies the program's present code; changes when it is reloaded. */
	uint64_t id() const {
		return m_id;
	}
	/** Attributes the vertex stage reads. */
	const std::vector<ShaderVertexInput>& vertexInputs() const {
		return m_vertexInputs;
	}
	/** One bit per attribute location the vertex stage reads. */
	uint32_t vertexInputMask() const {
		return m_vertexInputMask;
	}
	/** Color attachments the fragment stage writes. */
	uint32_t colorOutputCount() const {
		return m_colorOutputCount;
	}
	uint32_t pushConstantSize() const {
		return m_pushConstantSize;
	}
	const std::array<uint8_t, kMaxPushConstantBytes>& pushConstants() const {
		return m_pushConstants;
	}

   private:
	void release();

	std::shared_ptr<VKDevice> m_device;
	std::vector<Stage> m_stages;
	uint64_t m_id;
	std::vector<ShaderVertexInput> m_vertexInputs;
	uint32_t m_vertexInputMask = 0;
	uint32_t m_colorOutputCount = 0;
	uint32_t m_pushConstantSize = 0;
	std::array<uint8_t, kMaxPushConstantBytes> m_pushConstants{};
};

}  // namespace bird::vk

#endif	// BIRD_VK_SHADER_H
