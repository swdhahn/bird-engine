#include "MeshArrays.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#include "Buffer.h"

namespace bird {
namespace {

constexpr size_t kPositionComponents = 3;
constexpr size_t kTextureCoordComponents = 2;
constexpr size_t kTangentComponents = 4;

void requireFinite(const std::vector<float>& values, const char* name) {
	for (size_t i = 0; i < values.size(); i++) {
		if (!std::isfinite(values[i])) {
			throw std::invalid_argument(std::string("createMeshFromArrays: ") + name + "[" +
										std::to_string(i) + "] is not finite");
		}
	}
}

void validateArrays(const std::vector<float>& positions, const std::vector<uint32_t>& indices,
		const std::shared_ptr<Material>& material, const std::vector<float>& normals,
		const std::vector<float>& textureCoords, const std::vector<float>& tangents) {
	const std::string prefix = "createMeshFromArrays: ";
	if (positions.empty() || positions.size() % kPositionComponents != 0) {
		throw std::invalid_argument(prefix +
									"positions must hold a non-zero multiple of 3 floats, got " +
									std::to_string(positions.size()));
	}
	const size_t vertexCount = positions.size() / kPositionComponents;
	if (vertexCount > std::numeric_limits<uint32_t>::max()) {
		throw std::invalid_argument(prefix + "vertex count exceeds 32-bit indices");
	}
	if (indices.empty() || indices.size() % 3 != 0) {
		throw std::invalid_argument(prefix +
									"indices must hold a non-zero multiple of 3 values, got " +
									std::to_string(indices.size()));
	}
	for (size_t i = 0; i < indices.size(); i++) {
		if (indices[i] >= vertexCount) {
			throw std::invalid_argument(prefix + "indices[" + std::to_string(i) +
										"] = " + std::to_string(indices[i]) +
										" exceeds vertex count " + std::to_string(vertexCount));
		}
	}
	if (!normals.empty() && normals.size() != positions.size()) {
		throw std::invalid_argument(prefix + "normals must be empty or match positions (" +
									std::to_string(positions.size()) + " floats), got " +
									std::to_string(normals.size()));
	}
	if (!textureCoords.empty() && textureCoords.size() != vertexCount * kTextureCoordComponents) {
		throw std::invalid_argument(prefix +
									"textureCoords must be empty or hold 2 floats per vertex (" +
									std::to_string(vertexCount * kTextureCoordComponents) +
									"), got " + std::to_string(textureCoords.size()));
	}
	if (!tangents.empty() && tangents.size() != vertexCount * kTangentComponents) {
		throw std::invalid_argument(prefix + "tangents must be empty or hold 4 floats per vertex (" +
									std::to_string(vertexCount * kTangentComponents) +
									"), got " + std::to_string(tangents.size()));
	}
	if (material == nullptr) {
		throw std::invalid_argument(prefix + "material must not be null");
	}
	requireFinite(positions, "positions");
	requireFinite(normals, "normals");
	requireFinite(textureCoords, "textureCoords");
	requireFinite(tangents, "tangents");
}

template <typename T, uint8_t t_attributeSize = 3>
std::unique_ptr<Buffer<T, t_attributeSize>> makeStagedBuffer(
		const std::vector<T>& values, BufferMode mode) {
	auto data = std::make_unique<T[]>(values.size());
	std::memcpy(data.get(), values.data(), values.size() * sizeof(T));
	return BufferBuilder<T, t_attributeSize>(BUFFER_STAGED | mode)
			.data(std::move(data), values.size())
			.build();
}

}  // namespace

std::vector<float> computeSmoothNormals(
		const std::vector<float>& positions, const std::vector<uint32_t>& indices) {
	std::vector<float> normals(positions.size(), 0.0f);
	for (size_t t = 0; t + 2 < indices.size(); t += 3) {
		const float* a = &positions[indices[t] * kPositionComponents];
		const float* b = &positions[indices[t + 1] * kPositionComponents];
		const float* c = &positions[indices[t + 2] * kPositionComponents];
		const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
		const float e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
		// The unnormalized cross product weights each face by twice its area.
		const float face[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
				e1[0] * e2[1] - e1[1] * e2[0]};
		for (size_t corner = 0; corner < 3; corner++) {
			float* n = &normals[indices[t + corner] * kPositionComponents];
			n[0] += face[0];
			n[1] += face[1];
			n[2] += face[2];
		}
	}
	for (size_t v = 0; v < normals.size(); v += kPositionComponents) {
		float* n = &normals[v];
		const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (length > std::numeric_limits<float>::epsilon()) {
			n[0] /= length;
			n[1] /= length;
			n[2] /= length;
		} else {
			n[0] = 0.0f;
			n[1] = 1.0f;
			n[2] = 0.0f;
		}
	}
	return normals;
}

std::shared_ptr<Mesh> createMeshFromArrays(const std::vector<float>& positions,
		const std::vector<uint32_t>& indices, std::shared_ptr<Material> material,
		const std::vector<float>& normals, const std::vector<float>& textureCoords,
		const std::vector<float>& tangents) {
	validateArrays(positions, indices, material, normals, textureCoords, tangents);

	MeshBuilder builder;
	builder.setIndexBuffer(makeStagedBuffer(indices, BUFFER_ELEMENT_ARRAY))
			.setVertexBuffer(makeStagedBuffer(positions, BUFFER_ARRAY))
			.setNormalBuffer(makeStagedBuffer(
					normals.empty() ? computeSmoothNormals(positions, indices) : normals,
					BUFFER_ARRAY))
			.setMaterial(std::move(material));
	// An absent stream leaves the attribute disabled, which reads as zero.
	if (!textureCoords.empty()) {
		builder.setTextureCoordBuffer(makeStagedBuffer<float, 2>(textureCoords, BUFFER_ARRAY));
	}
	if (!tangents.empty()) {
		builder.setTangentBuffer(makeStagedBuffer<float, 4>(tangents, BUFFER_ARRAY));
	}
	return builder.build();
}

}  // namespace bird
