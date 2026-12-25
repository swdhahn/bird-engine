#include "VKMesh.h"

#include <stdexcept>

namespace bird::vk {

namespace {

struct Stream {
	uint32_t stride;
	VkFormat format;
};
constexpr std::array<Stream, VKMesh::kStreamCount> kStreams = {
		{{12, VK_FORMAT_R32G32B32_SFLOAT}, {12, VK_FORMAT_R32G32B32_SFLOAT},
				{8, VK_FORMAT_R32G32_SFLOAT}, {16, VK_FORMAT_R32G32B32A32_SFLOAT},
				{8, VK_FORMAT_R16G16B16A16_UINT}, {16, VK_FORMAT_R32G32B32A32_SFLOAT}}};

template <typename T, uint8_t N>
VKBuffer* rawBuffer(const std::unique_ptr<Buffer<T, N>>& buffer) {
	return buffer ? static_cast<VKBuffer*>(buffer->m_rawBuffer.get()) : nullptr;
}

template <typename T, uint8_t N>
void upload(const std::unique_ptr<Buffer<T, N>>& buffer) {
	if (buffer && buffer->getBufferSize() > 0) buffer->initialize();
}

}  // namespace

VKMesh::VKMesh(std::unique_ptr<Buffer<uint32_t>> indices, std::unique_ptr<Buffer<float>> positions,
		std::unique_ptr<Buffer<float>> normals, std::unique_ptr<Buffer<float, 2>> textureCoords,
		std::unique_ptr<Buffer<float, 4>> tangents)
	: Mesh(std::move(indices), std::move(positions), std::move(normals), std::move(textureCoords),
			  std::move(tangents)) {
	upload(m_indexBuffer);
	upload(m_vertexBuffer);
	upload(m_normalBuffer);
	upload(m_textureCoordBuffer);
	upload(m_tangentBuffer);
	updateStreamMask();
}

const VKBuffer* VKMesh::stream(uint32_t location) const {
	switch (location) {
		case 0:
			return rawBuffer(m_vertexBuffer);
		case 1:
			return rawBuffer(m_normalBuffer);
		case 2:
			return rawBuffer(m_textureCoordBuffer);
		case 3:
			return rawBuffer(m_tangentBuffer);
		case 4:
			return rawBuffer(m_jointBuffer);
		default:
			return rawBuffer(m_weightBuffer);
	}
}

void VKMesh::updateStreamMask() {
	m_streamMask = 0;
	for (uint32_t location = 0; location < kStreamCount; location++) {
		const VKBuffer* buffer = stream(location);
		if (buffer && buffer->hasStorage()) m_streamMask |= 1u << location;
	}
}

uint32_t VKMesh::indexCount() const {
	const auto* indices = m_sharedIndexBuffer ? m_sharedIndexBuffer.get() : m_indexBuffer.get();
	return indices ? static_cast<uint32_t>(indices->getBufferSize()) : 0;
}

void VKMesh::bind(VKCommands& commands, uint32_t mask) const {
	mask &= m_streamMask;
	for (uint32_t location = 0; location < kStreamCount; location++) {
		if (mask & (1u << location)) {
			commands.bindVertexBuffer(location, stream(location)->handle());
		}
	}
	const auto* indices = m_sharedIndexBuffer ? m_sharedIndexBuffer.get() : m_indexBuffer.get();
	if (indices) {
		commands.bindIndexBuffer(
				static_cast<const VKBuffer*>(indices->m_rawBuffer.get())->handle());
	}
}

void VKMesh::onSkinAttached() {
	upload(m_jointBuffer);
	upload(m_weightBuffer);
	updateStreamMask();
}

void VKMesh::uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count) {
	m_indexBuffer->initialize(std::move(indices), count);
}

void VKMesh::bindSharedIndices() {
	auto* buffer = dynamic_cast<VKBuffer*>(m_sharedIndexBuffer->m_rawBuffer.get());
	if (buffer == nullptr) {
		throw std::logic_error("VKMesh::bindSharedIndices: not a Vulkan index buffer");
	}
	// The first mesh to use a shared buffer uploads it.
	if (!buffer->hasStorage()) buffer->initialize();
	m_indexBuffer.reset();
}

std::vector<VkVertexInputBindingDescription> meshVertexBindings(uint32_t streamMask) {
	std::vector<VkVertexInputBindingDescription> bindings;
	for (uint32_t location = 0; location < VKMesh::kStreamCount; location++) {
		if (!(streamMask & (1u << location))) continue;
		bindings.push_back({location, kStreams[location].stride, VK_VERTEX_INPUT_RATE_VERTEX});
	}
	return bindings;
}

std::vector<VkVertexInputAttributeDescription> meshVertexAttributes(uint32_t streamMask) {
	std::vector<VkVertexInputAttributeDescription> attributes;
	for (uint32_t location = 0; location < VKMesh::kStreamCount; location++) {
		if (!(streamMask & (1u << location))) continue;
		attributes.push_back({location, location, kStreams[location].format, 0});
	}
	return attributes;
}

const VKVertexLayout& meshVertexLayout(uint32_t streamMask) {
	static const auto layouts = [] {
		std::array<std::unique_ptr<VKVertexLayout>, 1u << VKMesh::kStreamCount> all;
		for (uint32_t mask = 0; mask < all.size(); mask++) {
			all[mask] = std::make_unique<VKVertexLayout>(
					meshVertexBindings(mask), meshVertexAttributes(mask));
		}
		return all;
	}();
	return *layouts[streamMask & (layouts.size() - 1)];
}

}  // namespace bird::vk
