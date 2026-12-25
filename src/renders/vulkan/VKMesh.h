#ifndef BIRD_VK_MESH_H
#define BIRD_VK_MESH_H

#include <array>
#include <memory>
#include <vector>

#include "../generic/Mesh.h"
#include "VKBuffer.h"
#include "VKCommands.h"

namespace bird::vk {

/**
 * A mesh whose vertex streams are separate buffers, each bound at the slot of
 * its attribute location: position 0, normal 1, uv 2, tangent 3, and for
 * skinned meshes joint indices 4 (integers) and weights 5.
 */
class VKMesh : public Mesh {
   public:
	static constexpr uint32_t kStreamCount = 6;

	explicit VKMesh(std::unique_ptr<Buffer<uint32_t>> indices,
			std::unique_ptr<Buffer<float>> positions, std::unique_ptr<Buffer<float>> normals,
			std::unique_ptr<Buffer<float, 2>> textureCoords,
			std::unique_ptr<Buffer<float, 4>> tangents);

	void updateMesh() override {}

	/** One bit per stream the mesh has. */
	uint32_t streamMask() const {
		return m_streamMask;
	}
	uint32_t indexCount() const;
	/** Binds the indices and the streams of `mask` that the mesh has. */
	void bind(VKCommands& commands, uint32_t mask) const;

   protected:
	void onSkinAttached() override;
	void uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count) override;
	void bindSharedIndices() override;

   private:
	void updateStreamMask();
	const VKBuffer* stream(uint32_t location) const;

	uint32_t m_streamMask = 0;
};

/**
 * Layouts of a mesh's streams followed by the same further attributes: one
 * object per combination of streams.
 */
class VKMeshLayouts {
   public:
	VKMeshLayouts(const std::vector<VkVertexInputBindingDescription>& bindings,
			const std::vector<VkVertexInputAttributeDescription>& attributes);
	const VKVertexLayout& operator[](uint32_t streamMask) const {
		return *m_layouts[streamMask & (m_layouts.size() - 1)];
	}

   private:
	std::array<std::unique_ptr<VKVertexLayout>, 1u << VKMesh::kStreamCount> m_layouts;
};

}  // namespace bird::vk

#endif	// BIRD_VK_MESH_H
