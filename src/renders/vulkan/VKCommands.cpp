#include "VKCommands.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "VKContext.h"

namespace bird::vk {

namespace {

constexpr VkShaderStageFlags kPushStages =
		VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

}  // namespace

VKCommands::VKCommands(VKContext& context) : m_context(context) {
	resetBindings();
}

void VKCommands::resetBindings() {
	m_program = nullptr;
	m_vertexLayout = nullptr;
	m_pipelineDirty = true;
	m_vertexBuffers.fill({});
	m_indexBuffer = {};
	m_blocks.fill(m_context.emptyBlock());
	for (uint32_t i = 0; i < kTextureCount; i++) m_textures[i] = m_context.emptyTexture(i);
	m_vertexBuffers[kDefaultAttributeBinding] = {m_context.defaultAttributes(), 0};
	m_vertexDirty = 1u << kDefaultAttributeBinding;
	m_blocksDirty = m_localTexturesDirty = m_engineTexturesDirty = true;
}

void VKCommands::begin(VkCommandBuffer commands) {
	m_commands = commands;
	m_rendering = false;
	m_pipeline = VK_NULL_HANDLE;
	m_pipelineDirty = true;
	m_pushDirty = true;
	m_blocksDirty = true;
	m_localTexturesDirty = true;
	m_engineTexturesDirty = true;
	m_indexDirty = true;
	// Bindings nothing has set stay unset.
	m_vertexDirty = 0;
	for (uint32_t i = 0; i < kVertexBindingCount; i++) {
		if (m_vertexBuffers[i].buffer) m_vertexDirty |= 1u << i;
	}
}

void VKCommands::transition(std::initializer_list<std::pair<VKImage*, VKUse>> uses) {
	std::array<VkImageMemoryBarrier2, 8> barriers;
	size_t count = 0;
	for (const auto& [image, use] : uses) {
		const bool readOnly = use == VKUse::Sampled || use == VKUse::CopySource;
		if (image->use() == use && readOnly) continue;
		if (count == barriers.size()) {
			throw std::logic_error("VKCommands::transition: too many images at once");
		}
		barriers[count++] = imageBarrier(*image, image->use(), use);
		image->setUse(use);
	}
	if (count > 0) recordBarriers(m_commands, barriers.data(), count);
}

void VKCommands::beginRendering(const VKRenderPass& pass) {
	const bool hasDepth = pass.depth.image != nullptr;
	std::array<VkRenderingAttachmentInfo, VKTargetFormats::kMaxColors> colors;
	VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	const auto describe = [](const VKTarget& target, VkImageLayout layout) {
		VkRenderingAttachmentInfo info{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		info.imageView = target.image->layerView(target.level, target.layer);
		info.imageLayout = layout;
		info.loadOp = target.clear	   ? VK_ATTACHMENT_LOAD_OP_CLEAR
					  : target.discard ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
									   : VK_ATTACHMENT_LOAD_OP_LOAD;
		info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		info.clearValue = target.clearValue;
		return info;
	};
	const VKTarget& first = pass.colors.empty() ? pass.depth : pass.colors.front();
	const VkExtent2D full = first.image->extent();
	const VkExtent2D extent = {
			std::max(full.width >> first.level, 1u), std::max(full.height >> first.level, 1u)};

	m_formats = {};
	m_formats.colorCount = static_cast<uint32_t>(pass.colors.size());
	for (uint32_t i = 0; i < m_formats.colorCount; i++) {
		transition(*pass.colors[i].image, VKUse::ColorTarget);
		colors[i] = describe(pass.colors[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		m_formats.colors[i] = pass.colors[i].image->format();
	}
	if (hasDepth) {
		transition(*pass.depth.image, pass.depthReadOnly ? VKUse::Sampled : VKUse::DepthTarget);
		depth = describe(pass.depth,
				pass.depthReadOnly ? pass.depth.image->sampledLayout()
								   : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
		// GPUs that render in tiles need not copy it back.
		if (pass.depthReadOnly) depth.storeOp = VK_ATTACHMENT_STORE_OP_NONE_KHR;
		m_formats.depth = pass.depth.image->format();
	}

	VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
	info.renderArea.extent = extent;
	info.layerCount = 1;
	info.colorAttachmentCount = m_formats.colorCount;
	info.pColorAttachments = colors.data();
	info.pDepthAttachment = hasDepth ? &depth : nullptr;
	vkCmdBeginRenderingKHR(m_commands, &info);
	m_rendering = true;
	m_pipelineDirty = true;
	setViewport(0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height));
	setScissor(0, 0, extent.width, extent.height);
	setDepthBias(0.0f, 0.0f);
}

void VKCommands::endRendering() {
	vkCmdEndRenderingKHR(m_commands);
	m_rendering = false;
}

void VKCommands::setViewport(float x, float y, float width, float height) {
	const VkViewport viewport{x, y, width, height, 0.0f, 1.0f};
	vkCmdSetViewport(m_commands, 0, 1, &viewport);
}

void VKCommands::setFlippedViewport(VkExtent2D extent) {
	const float height = static_cast<float>(extent.height);
	setViewport(0, height, static_cast<float>(extent.width), -height);
}

void VKCommands::setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height) {
	const VkRect2D scissor{{x, y}, {width, height}};
	vkCmdSetScissor(m_commands, 0, 1, &scissor);
}

void VKCommands::setDepthBias(float constant, float slope) {
	vkCmdSetDepthBias(m_commands, constant, 0.0f, slope);
}

void VKCommands::setState(const VKRenderState& state) {
	if (state.packed() == m_state.packed()) return;
	m_state = state;
	m_pipelineDirty = true;
}

void VKCommands::bindProgram(const VKShader& program) {
	if (&program != m_program) {
		m_program = &program;
		m_pipelineDirty = true;
	}
	m_push = program.pushConstants();
	m_pushDirty = true;
}

void VKCommands::pushConstants(const void* data, uint32_t size, uint32_t offset) {
	std::memcpy(m_push.data() + offset, data, size);
	m_pushDirty = true;
}

void VKCommands::bindBlock(uint32_t binding, const VKSlice& block) {
	VKSlice& current = m_blocks[binding];
	if (current.bufferId == block.bufferId && current.offset == block.offset) return;
	current = block;
	m_blocksDirty = true;
}

void VKCommands::bindTexture(uint32_t binding, const VKSampledImage& texture) {
	VKSampledImage& current = m_textures[binding];
	if (current.id == texture.id) return;
	current = texture;
	(binding < kLocalTextureCount ? m_localTexturesDirty : m_engineTexturesDirty) = true;
}

void VKCommands::inheritBindings(const VKCommands& other) {
	m_blocks = other.m_blocks;
	m_textures = other.m_textures;
	m_blocksDirty = m_localTexturesDirty = m_engineTexturesDirty = true;
}

void VKCommands::setVertexLayout(const VKVertexLayout& layout) {
	if (&layout == m_vertexLayout) return;
	m_vertexLayout = &layout;
	m_pipelineDirty = true;
}

void VKCommands::bindVertexBuffer(uint32_t binding, VkBuffer buffer, VkDeviceSize offset) {
	VertexBinding& current = m_vertexBuffers[binding];
	if (current.buffer == buffer && current.offset == offset) return;
	current = {buffer, offset};
	m_vertexDirty |= 1u << binding;
}

void VKCommands::bindIndexBuffer(VkBuffer buffer, VkDeviceSize offset) {
	if (m_indexBuffer.buffer == buffer && m_indexBuffer.offset == offset) return;
	m_indexBuffer = {buffer, offset};
	m_indexDirty = true;
}

void VKCommands::applyPushConstants() {
	if (!m_pushDirty) return;
	m_pushDirty = false;
	if (m_program->pushConstantSize() == 0) return;
	vkCmdPushConstants(m_commands, m_context.descriptors().pipelineLayout(),
			kPushStages, 0, m_program->pushConstantSize(), m_push.data());
}

void VKCommands::applyDescriptors(VkPipelineBindPoint bindPoint) {
	if (bindPoint != m_setBindPoint) {
		m_setBindPoint = bindPoint;
		m_blocksDirty = m_localTexturesDirty = m_engineTexturesDirty = true;
	}
	if (!m_blocksDirty && !m_localTexturesDirty && !m_engineTexturesDirty) return;
	VKDescriptors& descriptors = m_context.descriptors();
	const auto bind = [&](uint32_t index, VkDescriptorSet set, uint32_t offsetCount = 0,
							  const uint32_t* offsets = nullptr) {
		vkCmdBindDescriptorSets(m_commands, bindPoint, descriptors.pipelineLayout(), index, 1,
				&set, offsetCount, offsets);
	};
	if (m_blocksDirty) {
		std::array<uint32_t, kDynamicBlockCount> offsets;
		for (uint32_t i = 0; i < kDynamicBlockCount; i++) {
			offsets[i] = static_cast<uint32_t>(m_blocks[i].offset);
		}
		bind(format::SHADER_SET_BLOCKS, descriptors.blocks(m_blocks), kDynamicBlockCount,
				offsets.data());
	}
	if (m_engineTexturesDirty) {
		bind(format::SHADER_SET_ENGINE_TEXTURES,
				descriptors.engineTextures(m_textures.data() + kLocalTextureCount));
	}
	if (m_localTexturesDirty) {
		bind(format::SHADER_SET_LOCAL_TEXTURES, descriptors.localTextures(m_textures.data()));
	}
	m_blocksDirty = m_localTexturesDirty = m_engineTexturesDirty = false;
}

void VKCommands::applyDrawState() {
	if (m_pipelineDirty) {
		m_pipelineDirty = false;
		const VkPipeline pipeline = m_context.pipelines().graphics(
				*m_program, *m_vertexLayout, m_state, m_formats);
		if (pipeline != m_pipeline) {
			vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
			m_pipeline = pipeline;
		}
	}
	applyDescriptors(VK_PIPELINE_BIND_POINT_GRAPHICS);
	applyPushConstants();
	for (uint32_t binding = 0; m_vertexDirty != 0; binding++, m_vertexDirty >>= 1) {
		if (!(m_vertexDirty & 1u)) continue;
		const VertexBinding& source = m_vertexBuffers[binding];
		vkCmdBindVertexBuffers(m_commands, binding, 1, &source.buffer, &source.offset);
	}
	if (m_indexDirty && m_indexBuffer.buffer) {
		vkCmdBindIndexBuffer(
				m_commands, m_indexBuffer.buffer, m_indexBuffer.offset, VK_INDEX_TYPE_UINT32);
		m_indexDirty = false;
	}
}

void VKCommands::draw(uint32_t vertexCount, uint32_t instanceCount) {
	applyDrawState();
	vkCmdDraw(m_commands, vertexCount, instanceCount, 0, 0);
}

void VKCommands::drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
		uint32_t firstInstance) {
	applyDrawState();
	vkCmdDrawIndexed(m_commands, indexCount, instanceCount, firstIndex, 0, firstInstance);
}

void VKCommands::drawIndexedIndirect(
		VkBuffer buffer, VkDeviceSize offset, uint32_t drawCount, uint32_t stride) {
	applyDrawState();
	vkCmdDrawIndexedIndirect(m_commands, buffer, offset, drawCount, stride);
}

std::unique_ptr<VKStorage> VKCommands::readBack(VKImage& image, uint32_t pixelSize) {
	const VkExtent2D extent = image.extent();
	auto pixels = std::make_unique<VKStorage>(m_context.device(),
			VkDeviceSize{extent.width} * extent.height * pixelSize,
			VK_BUFFER_USAGE_TRANSFER_DST_BIT, VKMemoryKind::Readback);
	transition(image, VKUse::CopySource);
	VkBufferImageCopy region{};
	region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	region.imageExtent = {extent.width, extent.height, 1};
	vkCmdCopyImageToBuffer(m_commands, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
			pixels->handle(), 1, &region);
	bufferBarrier(VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
			VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
	return pixels;
}

void VKCommands::bufferBarrier(VkPipelineStageFlags2 writers, VkAccessFlags2 writes,
		VkPipelineStageFlags2 readers, VkAccessFlags2 reads) {
	VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
	barrier.srcStageMask = writers;
	barrier.srcAccessMask = writes;
	barrier.dstStageMask = readers;
	barrier.dstAccessMask = reads;
	VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
	dependency.memoryBarrierCount = 1;
	dependency.pMemoryBarriers = &barrier;
	vkCmdPipelineBarrier2KHR(m_commands, &dependency);
}

void VKCommands::dispatch(const VKShader& program, const VKStorageBindings& storage, uint32_t x,
		uint32_t y, uint32_t z) {
	const VkPipelineLayout layout = m_context.descriptors().pipelineLayout();
	vkCmdBindPipeline(m_commands, VK_PIPELINE_BIND_POINT_COMPUTE,
			m_context.pipelines().compute(program));
	applyDescriptors(VK_PIPELINE_BIND_POINT_COMPUTE);
	const VkDescriptorSet set = m_context.descriptors().storage(storage);
	vkCmdBindDescriptorSets(m_commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout,
			format::SHADER_SET_STORAGE, 1, &set, 0, nullptr);
	if (program.pushConstantSize() > 0) {
		vkCmdPushConstants(m_commands, layout, kPushStages, 0, program.pushConstantSize(),
				program.pushConstants().data());
		m_pushDirty = true;
	}
	vkCmdDispatch(m_commands, x, y, z);
}

}  // namespace bird::vk
