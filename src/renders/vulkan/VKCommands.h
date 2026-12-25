#ifndef BIRD_VK_COMMANDS_H
#define BIRD_VK_COMMANDS_H

#include <array>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

#include "VKDescriptors.h"
#include "VKImage.h"
#include "VKPipelineCache.h"

namespace bird::vk {

class VKContext;
class VKStorage;

/** One image drawn to. */
struct VKTarget {
	VKImage* image = nullptr;
	/** Starts from `clearValue`; otherwise from the image's contents. */
	bool clear = false;
	VkClearValue clearValue{};
	uint32_t level = 0;
	/** Cube face, or slice of a 3D image. */
	uint32_t layer = 0;
	/** The contents are needed neither before nor cleared: all is drawn over. */
	bool discard = false;
};

/** The images a series of draws goes to; all share one size. */
struct VKRenderPass {
	std::vector<VKTarget> colors;
	/** image == nullptr: no depth. */
	VKTarget depth;
	/** Tests against depth without writing, so shaders may sample it too. */
	bool depthReadOnly = false;
};

/**
 * Records draws into a command buffer.
 *
 * Bindings and state persist until changed or the frame ends, also from one
 * command buffer to the next; only differences reach Vulkan, when something
 * is drawn. One thread uses a recorder at a time.
 */
class VKCommands {
   public:
	explicit VKCommands(VKContext& context);
	VKCommands(const VKCommands&) = delete;
	VKCommands& operator=(const VKCommands&) = delete;

	/** Forgets every binding: the last frame's resources may be gone. */
	void resetBindings();
	/** Directs recording to a command buffer that has begun. */
	void begin(VkCommandBuffer commands);
	VkCommandBuffer handle() const {
		return m_commands;
	}

	/** Prepares an image for a use, outside of rendering. */
	void transition(VKImage& image, VKUse use) {
		transition({{&image, use}});
	}
	void transition(std::initializer_list<std::pair<VKImage*, VKUse>> uses);

	/** Starts drawing to images, over their whole size. Prepares them too. */
	void beginRendering(const VKRenderPass& pass);
	void endRendering();
	bool isRendering() const {
		return m_rendering;
	}

	/** Pixel (0, 0) is the first in memory, where OpenGL has the lower left. */
	void setViewport(float x, float y, float width, float height);
	/** Covers the targets with y pointing up, as a window shows it. */
	void setFlippedViewport(VkExtent2D extent);
	void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height);
	void setDepthBias(float constant, float slope);

	void setState(const VKRenderState& state);
	/** Selects a program, with the push constants set on it. */
	void bindProgram(const VKShader& program);
	/** Sets push constants of the bound program for the following draws. */
	void pushConstants(const void* data, uint32_t size, uint32_t offset = 0);
	template <typename T>
	void pushConstants(const T& data) {
		pushConstants(&data, sizeof(T));
	}
	/** Attaches a uniform block to its binding (UBO_BINDING_*). */
	void bindBlock(uint32_t binding, const VKSlice& block);
	/** Attaches a texture to a sampler binding. */
	void bindTexture(uint32_t binding, const VKSampledImage& texture);
	/** Copies every binding of another recorder, to draw in the same surroundings. */
	void inheritBindings(const VKCommands& other);

	void setVertexLayout(const VKVertexLayout& layout);
	void bindVertexBuffer(uint32_t binding, VkBuffer buffer, VkDeviceSize offset = 0);
	void bindIndexBuffer(VkBuffer buffer, VkDeviceSize offset = 0);

	void draw(uint32_t vertexCount, uint32_t instanceCount = 1);
	void drawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0,
			uint32_t firstInstance = 0);
	void drawIndexedIndirect(
			VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride);
	/**
	 * Copies the first level of a color image to memory the CPU can read once
	 * the commands have run; call invalidate() on it first.
	 * @param pixelSize Bytes per pixel of the image's format.
	 */
	std::unique_ptr<VKStorage> readBack(VKImage& image, uint32_t pixelSize);
	/** Makes what earlier commands wrote to buffers visible to later ones. */
	void bufferBarrier(VkPipelineStageFlags2 writers, VkAccessFlags2 writes,
			VkPipelineStageFlags2 readers, VkAccessFlags2 reads);
	/**
	 * Runs a compute program, outside of rendering, with the present blocks
	 * and textures and the push constants set on the program.
	 */
	void dispatch(const VKShader& program, const VKStorageBindings& storage, uint32_t x,
			uint32_t y, uint32_t z);

   private:
	static constexpr uint32_t kVertexBindingCount = 16;
	struct VertexBinding {
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceSize offset = 0;
	};
	void applyDrawState();
	void applyPushConstants();
	void applyDescriptors(VkPipelineBindPoint bindPoint);

	VKContext& m_context;
	VkCommandBuffer m_commands = VK_NULL_HANDLE;
	bool m_rendering = false;
	VKTargetFormats m_formats;

	const VKShader* m_program = nullptr;
	const VKVertexLayout* m_vertexLayout = nullptr;
	VKRenderState m_state;
	VkPipeline m_pipeline = VK_NULL_HANDLE;
	std::array<uint8_t, kMaxPushConstantBytes> m_push{};
	VKBlockBindings m_blocks;
	std::array<VKSampledImage, kTextureCount> m_textures;
	std::array<VertexBinding, kVertexBindingCount> m_vertexBuffers;
	VertexBinding m_indexBuffer;

	/** What differs from the state of the command buffer. */
	bool m_pipelineDirty = true;
	bool m_pushDirty = true;
	bool m_blocksDirty = true;
	bool m_localTexturesDirty = true;
	bool m_engineTexturesDirty = true;
	bool m_indexDirty = true;
	uint32_t m_vertexDirty = ~0u;
	VkPipelineBindPoint m_setBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
};

}  // namespace bird::vk

#endif	// BIRD_VK_COMMANDS_H
