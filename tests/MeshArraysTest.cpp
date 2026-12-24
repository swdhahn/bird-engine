#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"

using namespace bird;

namespace {

// Unit quad in the XZ plane, wound so its face normal points up (+Y).
const std::vector<float> kQuadPositions = {0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 0, 0};
const std::vector<uint32_t> kQuadIndices = {0, 1, 2, 0, 2, 3};

std::shared_ptr<Material> anyMaterial() {
	return std::make_shared<Material>();
}

}  // namespace

TEST(MeshArrays, BuildsAMeshWithEveryProvidedStream) {
	const std::vector<float> normals(12, 0.0f);
	const std::vector<float> uvs = {0, 0, 0, 1, 1, 1, 1, 0};
	std::shared_ptr<Material> material = anyMaterial();
	std::shared_ptr<Mesh> mesh =
			createMeshFromArrays(kQuadPositions, kQuadIndices, material, normals, uvs);

	ASSERT_NE(mesh, nullptr);
	EXPECT_EQ(mesh->getIndexBuffer()->getBufferSize(), 6u);
	EXPECT_EQ(mesh->getVertexBuffer()->getBufferSize(), 12u);
	EXPECT_EQ(mesh->getNormalBuffer()->getBufferSize(), 12u);
	ASSERT_NE(mesh->getTextureCoordBuffer(), nullptr);
	EXPECT_EQ(mesh->getTextureCoordBuffer()->getBufferSize(), 8u);
	EXPECT_EQ(mesh->getMaterial(), material);
	const AABB& bounds = mesh->getLocalBounds();
	EXPECT_FLOAT_EQ(bounds.min.x, 0.0f);
	EXPECT_FLOAT_EQ(bounds.max.x, 1.0f);
	EXPECT_FLOAT_EQ(bounds.max.z, 1.0f);
}

TEST(MeshArrays, OmittedStreamsComputeNormalsAndSkipTextureCoords) {
	std::shared_ptr<Mesh> mesh = createMeshFromArrays(kQuadPositions, kQuadIndices, anyMaterial());

	EXPECT_EQ(mesh->getNormalBuffer()->getBufferSize(), 12u);
	EXPECT_EQ(mesh->getTextureCoordBuffer(), nullptr);
}

TEST(MeshArrays, SmoothNormalsFaceOutwardAndAreUnitLength) {
	const std::vector<float> normals = computeSmoothNormals(kQuadPositions, kQuadIndices);
	ASSERT_EQ(normals.size(), kQuadPositions.size());
	for (size_t v = 0; v < normals.size(); v += 3) {
		EXPECT_NEAR(normals[v], 0.0f, 1e-6f);
		EXPECT_NEAR(normals[v + 1], 1.0f, 1e-6f);
		EXPECT_NEAR(normals[v + 2], 0.0f, 1e-6f);
	}
}

TEST(MeshArrays, SmoothNormalsWeightSharedVerticesByFaceArea) {
	// Vertex 0 joins a large +Y triangle and a small +X triangle.
	const std::vector<float> positions = {0, 0, 0, 0, 0, 2, 2, 0, 0, 0, 1, 0, 0, 0, 1};
	const std::vector<uint32_t> indices = {0, 1, 2, 0, 3, 4};
	const std::vector<float> normals = computeSmoothNormals(positions, indices);
	EXPECT_GT(normals[1], normals[0]);	// the 4x larger face dominates
	EXPECT_NEAR(
			std::sqrt(normals[0] * normals[0] + normals[1] * normals[1] + normals[2] * normals[2]),
			1.0f, 1e-6f);
}

TEST(MeshArrays, DegenerateTrianglesFallBackToUp) {
	const std::vector<float> positions = {0, 0, 0, 1, 1, 1, 2, 2, 2};
	const std::vector<float> normals = computeSmoothNormals(positions, {0, 1, 2});
	EXPECT_FLOAT_EQ(normals[1], 1.0f);
}

TEST(MeshArrays, RejectsMalformedInput) {
	const float nan = std::numeric_limits<float>::quiet_NaN();
	auto build = [](const std::vector<float>& positions, const std::vector<uint32_t>& indices,
						 std::shared_ptr<Material> material, const std::vector<float>& normals = {},
						 const std::vector<float>& uvs = {}) {
		return createMeshFromArrays(positions, indices, std::move(material), normals, uvs);
	};
	EXPECT_THROW(build({}, kQuadIndices, anyMaterial()), std::invalid_argument);
	EXPECT_THROW(build({0, 0, 0, 1}, {0, 0, 0}, anyMaterial()), std::invalid_argument);
	EXPECT_THROW(build(kQuadPositions, {}, anyMaterial()), std::invalid_argument);
	EXPECT_THROW(build(kQuadPositions, {0, 1}, anyMaterial()), std::invalid_argument);
	EXPECT_THROW(build(kQuadPositions, {0, 1, 4}, anyMaterial()), std::invalid_argument);
	EXPECT_THROW(build(kQuadPositions, kQuadIndices, nullptr), std::invalid_argument);
	EXPECT_THROW(build(kQuadPositions, kQuadIndices, anyMaterial(), std::vector<float>(9, 0.0f)),
			std::invalid_argument);
	EXPECT_THROW(
			build(kQuadPositions, kQuadIndices, anyMaterial(), {}, std::vector<float>(6, 0.0f)),
			std::invalid_argument);
	std::vector<float> badPositions = kQuadPositions;
	badPositions[4] = nan;
	EXPECT_THROW(build(badPositions, kQuadIndices, anyMaterial()), std::invalid_argument);
}
