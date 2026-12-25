#ifndef BIRD_VK_MESH_H
#define BIRD_VK_MESH_H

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

/** Layout of a mesh's streams; one object per mask. */
const VKVertexLayout& meshVertexLayout(uint32_t streamMask);

/** The bindings and attributes meshVertexLayout() consists of, to extend. */
std::vector<VkVertexInputBindingDescription> meshVertexBindings(uint32_t streamMask);
std::vector<VkVertexInputAttributeDescription> meshVertexAttributes(uint32_t streamMask);

}  // namespace bird::vk

#endif	// BIRD_VK_MESH_H
