//
// Created by Seth Hahn on 11/30/22.
//

#ifndef BIRD_GLMESH_H
#define BIRD_GLMESH_H

#include "../generic/Mesh.h"
#include "GLBuffer.h"

namespace bird::gl {

/**
 * OpenGL Vertex Array Object (VAO) mesh implementation.
 *
 * Binds vertex streams to fixed attribute locations shared by every engine
 * shader: position 0, normal 1, uv 2, tangent 3, and for skinned meshes
 * joint indices 4 (integer) and joint weights 5.
 */
class GLMesh : public Mesh {
   public:
	static constexpr uint32_t ATTRIBUTE_POSITION = 0;
	static constexpr uint32_t ATTRIBUTE_NORMAL = 1;
	static constexpr uint32_t ATTRIBUTE_TEXCOORD = 2;
	static constexpr uint32_t ATTRIBUTE_TANGENT = 3;
	static constexpr uint32_t ATTRIBUTE_JOINTS = 4;
	static constexpr uint32_t ATTRIBUTE_WEIGHTS = 5;
	/** Reserved for an optional per-vertex color stream (authored sway weights). */
	static constexpr uint32_t ATTRIBUTE_COLOR = 6;
	/** First of the per-instance streams instanced draws add (foliage: 7 to 10). */
	static constexpr uint32_t ATTRIBUTE_FIRST_INSTANCE = 7;
	/** Constant (never enabled) attribute: offset added to every foliage instance. */
	static constexpr uint32_t ATTRIBUTE_INSTANCE_ORIGIN = 11;

	GLMesh(std::unique_ptr<Buffer<uint32_t>> indexBuffer,
		   std::unique_ptr<Buffer<float>> vertexBuffer,
		   std::unique_ptr<Buffer<float>> normalBuffer,
		   std::unique_ptr<Buffer<float, 2>> textureCoordBuffer,
		   std::unique_ptr<Buffer<float, 4>> tangentBuffer);
	~GLMesh();

	/** Re-uploads and reconfigures attribute pointers on the VAO. */
	void updateMesh() override;

	/** Returns native OpenGL VAO identifier. */
	const uint32_t& getVAO() const;

	/**
	 * Creates a second vertex array over this mesh's vertex streams and
	 * element buffer, at the standard locations, for instanced draws that
	 * add per-instance streams of their own without touching getVAO().
	 * The caller owns the result (glDeleteVertexArrays).
	 * @throws std::logic_error when the mesh has no uploaded positions.
	 */
	uint32_t createVertexArrayCopy() const;

   protected:
	void onSkinAttached() override;
	/** Binds this mesh's VAO first: the element buffer binding is VAO state. */
	void uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count) override;
	/**
	 * Binds the shared element buffer onto this VAO. The first mesh to bind
	 * a buffer allocates its storage; the buffer object, not the VAO, owns
	 * that storage, so later meshes bind the same name.
	 */
	void bindSharedIndices() override;

   private:
	uint32_t m_vao;
};

}  // namespace bird::gl

#endif	// BIRD_GLMESH_H
