//
// Created by Seth Hahn on 11/30/22.
//

#ifndef BIRD_MESH_H
#define BIRD_MESH_H

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "Bounds.h"
#include "Buffer.h"
#include "Material.h"

namespace bird {

class Mesh : public Resource {
   public:
	/**
	 * This creates a mesh object. DO NOT CALL THIS DIRECTLY.
	 * Use MeshBuilder instead UNLESS you handle the mesh loading
	 * for all graphics libraries.
	 * @param indexBuffer - the index buffer
	 * @param vertexBuffer - the vertex buffer
	 * @param normalBuffer - the normal buffer
	 * @param textureCoordBuffer - the texture coordinate buffer
	 * @param tangentBuffer - xyz tangent plus w handedness, or nullptr
	 */
	Mesh(std::unique_ptr<Buffer<uint32_t>> indexBuffer,
		 std::unique_ptr<Buffer<float>> vertexBuffer,
		 std::unique_ptr<Buffer<float>> normalBuffer,
		 std::unique_ptr<Buffer<float, 2>> textureCoordBuffer,
		 std::unique_ptr<Buffer<float, 4>> tangentBuffer = nullptr);
	virtual ~Mesh();

	/**
	 * This reloads the mesh into the graphics library. And does any
	 * needed calculations for the mesh. Call this when you have
	 * changed the mesh data.
	 */
	virtual void updateMesh() = 0;

	void read();
	void write();

	Buffer<uint32_t>* getIndexBuffer();
	Buffer<float>* getVertexBuffer();
	Buffer<float>* getNormalBuffer();
	Buffer<float, 2>* getTextureCoordBuffer();
	Buffer<float, 4>* getTangentBuffer();

	/**
	 * Replaces the triangle list while keeping every vertex stream, e.g. to
	 * switch a terrain chunk between level-of-detail index sets. The GPU
	 * copy is re-uploaded immediately.
	 *
	 * @param indices Triangle indices into the existing vertex streams.
	 * @param count Number of indices (a multiple of 3).
	 * @throws std::invalid_argument when the mesh has no index buffer, the
	 *         count is not a multiple of 3, or an index is out of range.
	 */
	void replaceIndices(std::unique_ptr<uint32_t[]> indices, size_t count);

	/**
	 * Draws with an element buffer owned outside this mesh. Every chunk of
	 * one level of detail binds the same buffer; the draw count is that
	 * buffer's size. Replaces any previous private or shared index buffer.
	 *
	 * @throws std::invalid_argument when the buffer is empty or its count
	 *         is not a multiple of 3.
	 */
	void useSharedIndexBuffer(std::shared_ptr<Buffer<uint32_t>> indices);

	/**
	 * Replaces the position stream in place. The count is the number of
	 * floats and must match the stream created with the mesh.
	 *
	 * @throws std::invalid_argument when the mesh has no positions or the
	 *         count differs.
	 */
	void replacePositions(const float* positions, size_t count);

	/**
	 * Replaces the normal stream in place. The count is the number of floats
	 * and must match the stream created with the mesh.
	 *
	 * @throws std::invalid_argument when the mesh has no normals or the
	 *         count differs.
	 */
	void replaceNormals(const float* normals, size_t count);

	/**
	 * Attaches skinning influences: four joint indices and four weights
	 * per vertex. A skinned mesh is drawn with the skinned shader variants
	 * when its object has a SkeletalAnimationComponent, and in its bind
	 * pose otherwise.
	 *
	 * @param joints Joint indices, 4 per vertex.
	 * @param weights Normalized weights, 4 per vertex.
	 * @throws std::invalid_argument when either buffer is null or the
	 *         element counts do not match the vertex count.
	 */
	void setSkin(std::unique_ptr<Buffer<uint16_t, 4>> joints,
				 std::unique_ptr<Buffer<float, 4>> weights);
	/** True once setSkin() succeeded. */
	bool isSkinned() const { return m_jointBuffer != nullptr; }
	Buffer<uint16_t, 4>* getJointBuffer() { return m_jointBuffer.get(); }
	/**
	 * Per-joint influence radii for animated culling bounds (see
	 * bird::skinnedBounds); empty for rigid meshes.
	 */
	void setJointRadii(std::vector<float> radii) { m_jointRadii = std::move(radii); }
	const std::vector<float>& getJointRadii() const { return m_jointRadii; }
	Buffer<float, 4>* getWeightBuffer() { return m_weightBuffer.get(); }

	/** Object-space AABB computed from the vertex positions at creation. */
	const AABB& getLocalBounds() const;

	/**
	 * Object-space bounding sphere computed from the vertex positions at
	 * creation (or after recomputeBounds()).
	 */
	const BoundingSphere& getLocalBoundingSphere() const;

	/**
	 * Recomputes the cached object-space AABB and bounding sphere from the
	 * current CPU-side vertex position buffer. Call after mutating vertex data.
	 */
	void recomputeBounds();

	/** Bumped by every recomputeBounds(); lets caches detect edited geometry. */
	uint64_t getBoundsRevision() const { return m_boundsRevision; }

	/**
	 * Bumped when an existing mesh's geometry changes. Building a mesh does
	 * not count: nothing can hold stale bounds of a mesh that just appeared.
	 */
	BIRD_NO_EXPORT static uint64_t boundsEpoch();

	void setMaterial(const std::shared_ptr<Material>& material);
	const std::shared_ptr<Material>& getMaterial() const;

   protected:
	std::unique_ptr<Buffer<uint32_t>> m_indexBuffer = nullptr;
	/** When set, getIndexBuffer() returns this instead of m_indexBuffer. */
	std::shared_ptr<Buffer<uint32_t>> m_sharedIndexBuffer;
	std::unique_ptr<Buffer<float>> m_vertexBuffer = nullptr;
	std::unique_ptr<Buffer<float>> m_normalBuffer = nullptr;
	std::unique_ptr<Buffer<float, 2>> m_textureCoordBuffer = nullptr;
	std::unique_ptr<Buffer<float, 4>> m_tangentBuffer = nullptr;
	std::unique_ptr<Buffer<uint16_t, 4>> m_jointBuffer = nullptr;
	std::unique_ptr<Buffer<float, 4>> m_weightBuffer = nullptr;
	std::vector<float> m_jointRadii;

	std::shared_ptr<Material> m_material = nullptr;
	AABB m_localBounds;
	BoundingSphere m_localSphere;
	uint64_t m_boundsRevision = 0;

	/** Backend hook: expose the new skin streams to the vertex stage. */
	virtual void onSkinAttached() {}

	/**
	 * Backend hook: store and upload a validated index list. The default
	 * keeps the CPU copy only; backends with GPU state must override it.
	 */
	virtual void uploadIndices(std::unique_ptr<uint32_t[]> indices, size_t count);

	/** Backend hook: bind m_sharedIndexBuffer as this mesh's element buffer. */
	virtual void bindSharedIndices();
};

/**
 * Fluent builder assembling a Mesh from vertex streams built in code.
 * Model files on disk load through ResourceManager::loadMesh instead.
 */
class MeshBuilder {
   public:
	MeshBuilder();
	~MeshBuilder();

	MeshBuilder& setIndexBuffer(std::unique_ptr<Buffer<uint32_t>> indexBuffer);
	MeshBuilder& setVertexBuffer(std::unique_ptr<Buffer<float>> vertexBuffer);
	MeshBuilder& setNormalBuffer(std::unique_ptr<Buffer<float>> normalBuffer);
	MeshBuilder& setTextureCoordBuffer(
		std::unique_ptr<Buffer<float, 2>> textureCoordBuffer);
	MeshBuilder& setTangentBuffer(std::unique_ptr<Buffer<float, 4>> tangentBuffer);
	/** Skinning streams; see Mesh::setSkin for the contract. */
	MeshBuilder& setSkinBuffers(std::unique_ptr<Buffer<uint16_t, 4>> joints,
								std::unique_ptr<Buffer<float, 4>> weights);
	MeshBuilder& setMaterial(std::shared_ptr<Material> material);

	/**
	 * Creates the mesh for the active backend and uploads its streams.
	 * @return The new mesh.
	 * @throws std::runtime_error when the backend lacks mesh support.
	 */
	std::shared_ptr<Mesh> build();

   private:
	std::unique_ptr<Buffer<uint32_t>> m_indexBuffer = nullptr;
	std::unique_ptr<Buffer<float>> m_vertexBuffer = nullptr;
	std::unique_ptr<Buffer<float>> m_normalBuffer = nullptr;
	std::unique_ptr<Buffer<float, 2>> m_textureCoordBuffer = nullptr;
	std::unique_ptr<Buffer<float, 4>> m_tangentBuffer = nullptr;
	std::unique_ptr<Buffer<uint16_t, 4>> m_jointBuffer = nullptr;
	std::unique_ptr<Buffer<float, 4>> m_weightBuffer = nullptr;
	std::shared_ptr<Material> m_material = nullptr;
};
}  // namespace bird

#endif	// BIRD_MESH_H
