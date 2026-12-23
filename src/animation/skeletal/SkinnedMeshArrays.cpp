#include "SkinnedMeshArrays.h"

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "../../renders/generic/Buffer.h"
#include "../../renders/generic/MeshArrays.h"
#include "PoseOps.h"
#include "SkeletalAnimationComponent.h"
#include "SkeletalAsset.h"
#include "Skeleton.h"

namespace bird {

namespace {

constexpr size_t kInfluences = 4;

/** Validates the skin arrays and packs them as a SkinStream (weights normalized). */
SkinStream skinStream(const std::vector<uint32_t>& joints, const std::vector<float>& weights,
		size_t vertexCount, int32_t jointCount) {
	const std::string prefix = "createSkinnedMeshFromArrays: ";
	if (joints.size() != vertexCount * kInfluences ||
			weights.size() != vertexCount * kInfluences) {
		throw std::invalid_argument(prefix + "expected " +
									std::to_string(vertexCount * kInfluences) +
									" joints and weights (four per vertex), got " +
									std::to_string(joints.size()) + " and " +
									std::to_string(weights.size()));
	}
	SkinStream skin;
	skin.joints.resize(vertexCount);
	skin.weights.resize(vertexCount);
	for (size_t v = 0; v < vertexCount; v++) {
		float sum = 0.0f;
		for (size_t k = 0; k < kInfluences; k++) {
			const uint32_t joint = joints[v * kInfluences + k];
			const float weight = weights[v * kInfluences + k];
			if (joint >= static_cast<uint32_t>(jointCount) || joint > 0xFFFFu) {
				throw std::invalid_argument(prefix + "joint " + std::to_string(joint) +
											" of vertex " + std::to_string(v) +
											" is outside the skeleton");
			}
			if (!std::isfinite(weight) || weight < 0.0f) {
				throw std::invalid_argument(prefix + "vertex " + std::to_string(v) +
											" has a negative or non-finite weight");
			}
			skin.joints[v][k] = static_cast<uint16_t>(joint);
			skin.weights[v][k] = weight;
			sum += weight;
		}
		if (!(sum > 0.0f)) {
			throw std::invalid_argument(
					prefix + "vertex " + std::to_string(v) + " has no weight");
		}
		for (size_t k = 0; k < kInfluences; k++) skin.weights[v][k] /= sum;
	}
	return skin;
}

}  // namespace

std::shared_ptr<Mesh> createSkinnedMeshFromArrays(const std::vector<float>& positions,
		const std::vector<uint32_t>& indices, std::shared_ptr<Material> material,
		const std::vector<float>& normals, const std::vector<float>& textureCoords,
		const std::vector<uint32_t>& joints, const std::vector<float>& weights,
		const SkeletalAnimationComponent* skeleton) {
	if (skeleton == nullptr || !skeleton->getAsset() || !skeleton->getAsset()->skeleton) {
		throw std::invalid_argument("createSkinnedMeshFromArrays: skeleton is null");
	}
	const Skeleton& rig = *skeleton->getAsset()->skeleton;
	const size_t vertexCount = positions.size() / 3;
	// Validate and normalize the skin before building anything.
	const SkinStream skin = skinStream(joints, weights, vertexCount, rig.getJointCount());
	// createMeshFromArrays validates the remaining arrays and builds the rigid streams.
	std::shared_ptr<Mesh> rigid =
			createMeshFromArrays(positions, indices, std::move(material), normals, textureCoords);

	auto copyFloats = [](const Buffer<float>* source) {
		auto data = std::make_unique<float[]>(source->getBufferSize());
		std::memcpy(data.get(), source->m_pData.get(), source->getBufferSize() * sizeof(float));
		return BufferBuilder<float>(BUFFER_STAGED | BUFFER_ARRAY)
				.data(std::move(data), source->getBufferSize())
				.build();
	};
	auto indexData = std::make_unique<uint32_t[]>(indices.size());
	std::memcpy(indexData.get(), indices.data(), indices.size() * sizeof(uint32_t));
	auto jointData = std::make_unique<uint16_t[]>(vertexCount * kInfluences);
	auto weightData = std::make_unique<float[]>(vertexCount * kInfluences);
	for (size_t v = 0; v < vertexCount; v++) {
		for (size_t k = 0; k < kInfluences; k++) {
			jointData[v * kInfluences + k] = skin.joints[v][k];
			weightData[v * kInfluences + k] = skin.weights[v][k];
		}
	}
	MeshBuilder builder;
	builder.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
								   .data(std::move(indexData), indices.size())
								   .build())
			.setVertexBuffer(copyFloats(rigid->getVertexBuffer()))
			.setNormalBuffer(copyFloats(rigid->getNormalBuffer()))
			.setSkinBuffers(BufferBuilder<uint16_t, 4>(BUFFER_STAGED | BUFFER_ARRAY)
									.data(std::move(jointData), vertexCount * kInfluences)
									.build(),
					BufferBuilder<float, 4>(BUFFER_STAGED | BUFFER_ARRAY)
							.data(std::move(weightData), vertexCount * kInfluences)
							.build())
			.setMaterial(rigid->getMaterial());
	if (auto* uvs = rigid->getTextureCoordBuffer(); uvs != nullptr && uvs->m_pData) {
		auto data = std::make_unique<float[]>(uvs->getBufferSize());
		std::memcpy(data.get(), uvs->m_pData.get(), uvs->getBufferSize() * sizeof(float));
		builder.setTextureCoordBuffer(BufferBuilder<float, 2>(BUFFER_STAGED | BUFFER_ARRAY)
											  .data(std::move(data), uvs->getBufferSize())
											  .build());
	}
	std::shared_ptr<Mesh> mesh = builder.build();
	mesh->setJointRadii(computeJointRadii(rig, skin, positions.data(), vertexCount));
	return mesh;
}

}  // namespace bird
