#ifndef BIRD_ML_MESH_H
#define BIRD_ML_MESH_H

#include "../generic/Mesh.h"
#include "MLBuffer.h"

namespace bird::metal {

class MLRenderEncoder;

/** Mesh whose streams feed the fixed locations of metal::attribute. */
class MLMesh : public Mesh {
   public:
	MLMesh(std::unique_ptr<Buffer<uint32_t>> indices, std::unique_ptr<Buffer<float>> positions,
			std::unique_ptr<Buffer<float>> normals,
			std::unique_ptr<Buffer<float, 2>> textureCoords,
			std::unique_ptr<Buffer<float, 4>> tangents);

	void updateMesh() override {}

	/** Sets the vertex streams of the next draws; missing ones read (0, 0, 0, 1). */
	void bindStreams(MLRenderEncoder& encoder) const;
	/** The index buffer; throws std::logic_error when the mesh has none. */
	MLSlice indices() const;
	uint32_t indexCount() const;

   protected:
	void onSkinAttached() override;
	void uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count) override;
	void bindSharedIndices() override;
};

/** The Metal side of a mesh this backend created. */
inline const MLMesh& native(const Mesh& mesh) {
	return static_cast<const MLMesh&>(mesh);
}

}  // namespace bird::metal

#endif	// BIRD_ML_MESH_H
