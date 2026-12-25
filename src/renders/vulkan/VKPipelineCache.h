#ifndef BIRD_VK_PIPELINE_CACHE_H
#define BIRD_VK_PIPELINE_CACHE_H

#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "VKDevice.h"
#include "VKShader.h"

namespace bird::vk {

/** Color blending configurations used by the passes. */
enum class VKBlend : uint8_t {
	None,
	/** src * a + dst * (1 - a). */
	Alpha,
	/** src * a + dst; transparent additive materials. */
	AdditiveAlpha,
	/** src + dst; light accumulation. */
	Additive,
	/** src + dst * a; a = what fog leaves of the background. */
	Fog
};

enum class VKCull : uint8_t { None, Back, Front };
enum class VKDepthFunc : uint8_t { Less, LessEqual, Greater, Always };
enum class VKTopology : uint8_t { Triangles, Lines };

/** Fixed-function state of a draw. */
struct VKRenderState {
	VKBlend blend = VKBlend::None;
	VKCull cull = VKCull::None;
	VKDepthFunc depthFunc = VKDepthFunc::Less;
	VKTopology topology = VKTopology::Triangles;
	bool depthTest = false;
	bool depthWrite = false;
	/** Draws what lies before the near and beyond the far plane. */
	bool depthClamp = false;
	/** Applies the bias of VKCommands::setDepthBias(). */
	bool depthBias = false;

	/** The state in 16 bits, distinct for distinct states. */
	uint32_t packed() const {
		return static_cast<uint32_t>(blend) | static_cast<uint32_t>(cull) << 3 |
			   static_cast<uint32_t>(depthFunc) << 5 | static_cast<uint32_t>(topology) << 7 |
			   depthTest << 8 | depthWrite << 9 | depthClamp << 10 | depthBias << 11;
	}
};

/** Where a vertex stage's attributes come from. Compared by identity. */
class VKVertexLayout {
   public:
	VKVertexLayout(std::vector<VkVertexInputBindingDescription> bindings,
			std::vector<VkVertexInputAttributeDescription> attributes)
		: bindings(std::move(bindings)),
		  attributes(std::move(attributes)),
		  id(nextUniqueId()) {}
	VKVertexLayout(const VKVertexLayout&) = delete;
	VKVertexLayout& operator=(const VKVertexLayout&) = delete;

	const std::vector<VkVertexInputBindingDescription> bindings;
	const std::vector<VkVertexInputAttributeDescription> attributes;
	const uint64_t id;
};

/**
 * Binding of a buffer holding (0, 0, 0, 1), as floats and then as integers.
 * Attributes that a layout lacks read it, as OpenGL reads its defaults.
 */
constexpr uint32_t kDefaultAttributeBinding = 15;

/** Formats of the attachments a pipeline draws to. */
struct VKTargetFormats {
	static constexpr uint32_t kMaxColors = 4;
	std::array<VkFormat, kMaxColors> colors{};
	uint32_t colorCount = 0;
	VkFormat depth = VK_FORMAT_UNDEFINED;
};

/** Everything a graphics pipeline is made of. */
struct VKPipelineKey {
	uint64_t shader = 0;
	uint64_t vertexLayout = 0;
	uint64_t formats = 0;
	uint32_t state = 0;

	VKPipelineKey() = default;
	VKPipelineKey(uint64_t shader, uint64_t vertexLayout, const VKRenderState& state,
			const VKTargetFormats& formats);
	bool operator==(const VKPipelineKey& other) const {
		return shader == other.shader && vertexLayout == other.vertexLayout &&
			   formats == other.formats && state == other.state;
	}
};

struct VKPipelineKeyHash {
	size_t operator()(const VKPipelineKey& key) const;
};

/**
 * Creates graphics pipelines when first drawn with, and keeps them. What the
 * driver compiled is saved between runs. Thread-safe.
 */
class VKPipelineCache {
   public:
	/** @param file Where compiled pipelines are kept, or empty for nowhere. */
	VKPipelineCache(std::shared_ptr<VKDevice> device, VkPipelineLayout layout, std::string file);
	~VKPipelineCache();
	VKPipelineCache(const VKPipelineCache&) = delete;
	VKPipelineCache& operator=(const VKPipelineCache&) = delete;

	VkPipeline graphics(const VKShader& shader, const VKVertexLayout& vertexLayout,
			const VKRenderState& state, const VKTargetFormats& formats);
	VkPipeline compute(const VKShader& shader);
	/** Destroys the pipelines of a program that is gone or was reloaded. */
	void forget(uint64_t shader);
	/** Writes the driver's cache to the file. */
	void save() const;

   private:
	VkPipeline createGraphics(const VKShader& shader, const VKVertexLayout& vertexLayout,
			const VKRenderState& state, const VKTargetFormats& formats) const;
	std::vector<char> readFile() const;

	std::shared_ptr<VKDevice> m_device;
	VkPipelineLayout m_layout;
	std::string m_file;
	VkPipelineCache m_driverCache = VK_NULL_HANDLE;
	std::mutex m_mutex;
	std::unordered_map<VKPipelineKey, VkPipeline, VKPipelineKeyHash> m_pipelines;
};

}  // namespace bird::vk

#endif	// BIRD_VK_PIPELINE_CACHE_H
