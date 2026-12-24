#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "editor/FoliageBrush.h"
#include "foliage/FoliageCulling.h"
#include "foliage/FoliageInteractor.h"
#include "foliage/FoliageLodGenerator.h"
#include "foliage/FoliageMaterial.h"
#include "foliage/FoliagePackage.h"
#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageSystem.h"
#include "foliage/FoliageTypes.h"
#include "foliage/ImpostorAtlas.h"
#include "physics/CollisionShape.h"
#include "physics/PhysicsServer.h"
#include "renders/generic/FrustumCuller.h"
#include "renders/generic/Buffer.h"
#include "renders/generic/Material.h"
#include "renders/generic/Mesh.h"
#include "renders/generic/MeshArrays.h"
#include "terrain/HeightField.h"
#include "terrain/TerrainComponent.h"
#include "terrain/TerrainMaterial.h"

using namespace bird;

namespace {

/** A grid mesh of quads x quads cells, 1 m wide and `height` tall (a "bush"). */
std::shared_ptr<Mesh> gridMesh(uint32_t quads, float height = 1.0f) {
	std::vector<float> positions;
	std::vector<uint32_t> indices;
	for (uint32_t z = 0; z <= quads; z++) {
		for (uint32_t x = 0; x <= quads; x++) {
			const float u = static_cast<float>(x) / quads;
			const float v = static_cast<float>(z) / quads;
			positions.insert(positions.end(),
					{u - 0.5f, height * std::sin(u * 3.14159f) * std::sin(v * 3.14159f), v - 0.5f});
		}
	}
	for (uint32_t z = 0; z < quads; z++) {
		for (uint32_t x = 0; x < quads; x++) {
			const uint32_t a = z * (quads + 1) + x;
			const uint32_t b = a + 1;
			const uint32_t c = a + quads + 1;
			const uint32_t d = c + 1;
			indices.insert(indices.end(), {a, c, b, b, c, d});
		}
	}
	// Lift one vertex so the bounds reach the requested height exactly.
	positions[1] = height;
	return createMeshFromArrays(positions, indices, std::make_shared<Material>());
}

/**
 * gridMesh(quads) split flat shaded: three vertices per triangle carrying its
 * face normal, the way low-poly models store their facets.
 */
std::shared_ptr<Mesh> facetedGridMesh(uint32_t quads) {
	auto smooth = gridMesh(quads);
	const float* p = smooth->getVertexBuffer()->m_pData.get();
	const uint32_t* idx = smooth->getIndexBuffer()->m_pData.get();
	const size_t indexCount = smooth->getIndexBuffer()->getBufferSize();
	std::vector<float> positions, normals;
	std::vector<uint32_t> indices;
	for (size_t i = 0; i < indexCount; i += 3) {
		const Vector3 a(p[idx[i] * 3], p[idx[i] * 3 + 1], p[idx[i] * 3 + 2]);
		const Vector3 b(p[idx[i + 1] * 3], p[idx[i + 1] * 3 + 1], p[idx[i + 1] * 3 + 2]);
		const Vector3 c(p[idx[i + 2] * 3], p[idx[i + 2] * 3 + 1], p[idx[i + 2] * 3 + 2]);
		const Vector3 n = glm::normalize(glm::cross(b - a, c - a));
		for (const Vector3& v : {a, b, c}) {
			indices.push_back(static_cast<uint32_t>(positions.size() / 3));
			positions.insert(positions.end(), {v.x, v.y, v.z});
			normals.insert(normals.end(), {n.x, n.y, n.z});
		}
	}
	return createMeshFromArrays(positions, indices, std::make_shared<Material>(), normals);
}

/** Whether every triangle of `mesh` carries its own face normal on all three corners. */
bool everyTriangleFlat(Mesh& mesh) {
	const float* p = mesh.getVertexBuffer()->m_pData.get();
	const float* n = mesh.getNormalBuffer()->m_pData.get();
	const uint32_t* idx = mesh.getIndexBuffer()->m_pData.get();
	const size_t indexCount = mesh.getIndexBuffer()->getBufferSize();
	for (size_t i = 0; i < indexCount; i += 3) {
		auto at = [&](const float* data, uint32_t v) {
			return Vector3(data[v * 3], data[v * 3 + 1], data[v * 3 + 2]);
		};
		const Vector3 face = glm::normalize(glm::cross(at(p, idx[i + 1]) - at(p, idx[i]),
				at(p, idx[i + 2]) - at(p, idx[i])));
		for (size_t k = 0; k < 3; k++) {
			if (glm::dot(at(n, idx[i + k]), face) < 0.999f) return false;
		}
	}
	return true;
}

std::shared_ptr<FoliagePrototype> bushPrototype() {
	return FoliagePrototype::fromMeshes({gridMesh(16)});
}

std::vector<float> instanceAt(float x, float z, float scale = 1.0f) {
	return {x, 0.0f, z, 0.0f, scale, 0.5f, 0.0f, 0.0f};
}

FoliageView cameraView(const Vector3& eye, const Vector3& target, float farPlane = 500.0f) {
	const Matrix4 view = glm::lookAt(eye, target, Vector3(0.0f, 1.0f, 0.0f));
	const Matrix4 projection = glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.1f, farPlane);
	FoliageView result;
	result.frustum = Frustum::fromViewProjection(projection * view);
	result.cameraPosition = eye;
	result.projectionScale = projection[1][1];
	return result;
}

std::string tempPath(const char* name) {
	return std::string(::testing::TempDir()) + name;
}

}  // namespace

// --------------------------------------------------------------- types

TEST(FoliageTypes, HalfFloatsRoundTripTheRangeFoliageUses) {
	for (float value : {0.0f, 1.0f, 0.5f, 0.999f, 2.75f, 100.0f, -3.5f, 0.0001f}) {
		const float back = foliage::halfToFloat(foliage::floatToHalf(value));
		EXPECT_NEAR(back, value, std::abs(value) * 1e-3f + 1e-4f) << value;
	}
	EXPECT_EQ(foliage::halfToFloat(foliage::floatToHalf(1.0e6f)), 65504.0f);  // saturates
}

TEST(FoliageTypes, RankIsDeterministicUniformAndBelowOne) {
	std::vector<int> buckets(10, 0);
	for (uint32_t id = 0; id < 100000; id++) {
		const float rank = foliage::rankFromId(id);
		ASSERT_GE(rank, 0.0f);
		ASSERT_LT(rank, 1.0f);
		buckets[static_cast<size_t>(rank * 10.0f)]++;
	}
	for (int count : buckets) EXPECT_NEAR(count, 10000, 500);
	EXPECT_EQ(foliage::rankFromId(77), foliage::rankFromId(77));
	EXPECT_NE(foliage::rankFromId(77), foliage::rankFromId(78));
}

TEST(FoliageTypes, PacksThirtyTwoByteRecordsAndValidatesInput) {
	const std::vector<float> values = {1.0f, 2.0f, 3.0f, 1.25f, 1.5f, 0.8f, 0.0f, 0.0f};
	const FoliageInstance instance = foliage::fromFloats(values.data(), Vector3(0, 1, 0), 9);
	EXPECT_EQ(instance.id, 9u);
	EXPECT_EQ(instance.rank, foliage::halfToFloat(foliage::floatToHalf(foliage::rankFromId(9))));
	const FoliageInstanceGpu gpu = foliage::pack(instance);
	EXPECT_EQ(gpu.position[0], 1.0f);
	EXPECT_EQ(gpu.position[2], 3.0f);
	EXPECT_NEAR(foliage::halfToFloat(gpu.scaleRank[0]), 1.5f, 1e-3f);
	EXPECT_EQ(foliage::halfToFloat(gpu.scaleRank[1]), instance.rank);
	EXPECT_EQ(gpu.variation[0], static_cast<uint8_t>(std::lround(0.8f * 255.0f)));
	float out[FOLIAGE_INSTANCE_FLOATS];
	foliage::toFloats(instance, out);
	EXPECT_NEAR(out[3], 1.25f, 1e-4f);
	EXPECT_NEAR(out[4], 1.5f, 1e-6f);

	std::vector<float> marked = values;
	marked[7] = 0.7312f;
	const FoliageInstance own = foliage::fromFloats(marked.data(), Vector3(0, 1, 0), 9);
	const FoliageInstanceGpu record = foliage::pack(own);
	EXPECT_NEAR((record.variation[1] * 256 + record.variation[2]) / 65535.0f, 0.7312f, 1e-5f);
	foliage::toFloats(own, out);
	EXPECT_EQ(out[7], 0.7312f);

	std::vector<float> bad = values;
	bad[4] = 0.0f;
	EXPECT_THROW(foliage::fromFloats(bad.data(), Vector3(0, 1, 0), 0), std::invalid_argument);
	bad = values;
	bad[0] = std::nanf("");
	EXPECT_THROW(foliage::fromFloats(bad.data(), Vector3(0, 1, 0), 0), std::invalid_argument);
}

TEST(FoliageTypes, GroundAlignmentTiltsTowardTheNormal) {
	const std::vector<float> aligned = {0, 0, 0, 0.0f, 1.0f, 0.5f, 1.0f, 0.0f};
	const Vector3 normal = glm::normalize(Vector3(1.0f, 1.0f, 0.0f));
	const FoliageInstance instance = foliage::fromFloats(aligned.data(), normal, 0);
	const Vector3 up = instance.rotation * Vector3(0.0f, 1.0f, 0.0f);
	EXPECT_NEAR(glm::dot(up, normal), 1.0f, 1e-4f);
}

// ------------------------------------------------------------- culling

TEST(FoliageCulling, DensityFallsSmoothlyToTheFloor) {
	EXPECT_FLOAT_EQ(foliage::densityAt(0.0f, 10.0f, 50.0f, 0.35f), 1.0f);
	EXPECT_FLOAT_EQ(foliage::densityAt(10.0f, 10.0f, 50.0f, 0.35f), 1.0f);
	EXPECT_FLOAT_EQ(foliage::densityAt(50.0f, 10.0f, 50.0f, 0.35f), 0.35f);
	EXPECT_FLOAT_EQ(foliage::densityAt(500.0f, 10.0f, 50.0f, 0.35f), 0.35f);
	float previous = 1.0f;
	for (float d = 10.0f; d <= 50.0f; d += 0.5f) {
		const float density = foliage::densityAt(d, 10.0f, 50.0f, 0.35f);
		EXPECT_LE(density, previous + 1e-6f);
		previous = density;
	}
	EXPECT_FLOAT_EQ(foliage::densityAt(40.0f, 10.0f, 50.0f, 1.0f), 1.0f);  // floor 1: off
}

TEST(FoliageCulling, KeptPrefixIsExactlyTheInstancesBelowTheDensity) {
	std::vector<FoliageInstance> sorted;
	for (uint32_t id = 0; id < 5000; id++) {
		FoliageInstance instance;
		instance.id = id;
		instance.rank = foliage::halfToFloat(foliage::floatToHalf(foliage::rankFromId(id)));
		sorted.push_back(instance);
	}
	std::sort(sorted.begin(), sorted.end(),
			[](const FoliageInstance& a, const FoliageInstance& b) { return a.rank < b.rank; });
	for (float density : {0.0f, 0.1f, 0.35f, 0.5f, 0.9999f, 1.0f}) {
		const uint32_t prefix = foliage::keptPrefix(sorted, density);
		const auto expected =
				std::count_if(sorted.begin(), sorted.end(), [density](const FoliageInstance& i) {
					return density >= 1.0f || i.rank < density;
				});
		EXPECT_EQ(prefix, static_cast<uint32_t>(expected)) << density;
		// A prefix is a uniform subset: the kept share tracks the density.
		EXPECT_NEAR(static_cast<float>(prefix) / sorted.size(), density, 0.03f);
	}
}

TEST(FoliageCulling, BoxDistancesBoundEveryPointInside) {
	AABB box;
	box.expand(Vector3(10.0f, 0.0f, 10.0f));
	box.expand(Vector3(20.0f, 5.0f, 30.0f));
	const Vector3 eye(0.0f, 2.0f, 0.0f);
	const float nearest = foliage::nearestDistance(box, eye);
	const float farthest = foliage::farthestDistance(box, eye);
	EXPECT_NEAR(nearest, glm::length(Vector3(10.0f, 0.0f, 10.0f)), 1e-4f);
	EXPECT_NEAR(farthest, glm::length(Vector3(20.0f, 3.0f, 30.0f)), 1e-4f);
	EXPECT_EQ(foliage::nearestDistance(box, Vector3(15.0f, 1.0f, 15.0f)), 0.0f);
}

TEST(FoliageCulling, LodBandsTileTheDistanceRange) {
	auto prototype = bushPrototype();
	prototype->generateLods(3);
	prototype->setMaxDrawDistance(400.0f);
	const float scale = 1.0f / std::tan(glm::radians(35.0f));

	auto bands = foliage::lodBands(*prototype, scale, false, false);
	ASSERT_EQ(bands.size(), 3u);
	EXPECT_EQ(bands[0].nearDistance, 0.0f);
	for (size_t i = 0; i + 1 < bands.size(); i++) {
		EXPECT_EQ(bands[i].lod, i);
		EXPECT_FLOAT_EQ(bands[i].farDistance, bands[i + 1].nearDistance);
		EXPECT_LT(bands[i].nearDistance, bands[i].farDistance);
	}
	EXPECT_NEAR(bands[0].farDistance,
			prototype->getBoundingRadius() * scale / prototype->getLodScreenSize(0), 1e-3f);

	// The impostor takes over past the last level, up to the draw distance.
	prototype->setImpostorMode(FoliageImpostorMode::Billboard);
	bands = foliage::lodBands(*prototype, scale, false, true);
	ASSERT_EQ(bands.size(), 4u);
	EXPECT_EQ(bands.back().lod, FOLIAGE_IMPOSTOR_LOD);
	EXPECT_FLOAT_EQ(bands.back().farDistance, 400.0f);
	EXPECT_EQ(foliage::lodBands(*prototype, scale, false, false).size(), 3u);  // not baked yet

	// Shadows: cheaper levels and a shorter reach.
	prototype->setShadowDistance(5.0f);
	prototype->setShadowLodBias(1);
	bands = foliage::lodBands(*prototype, scale, true, true);
	ASSERT_FALSE(bands.empty());
	EXPECT_EQ(bands[0].lod, 1u);
	EXPECT_LE(bands.back().farDistance, 5.0f);
}

// ----------------------------------------------------------- prototype

TEST(FoliageCulling, BatchesGroupDrawsSharingPrototypeLevelAndBand) {
	auto draw = [](uint32_t prototype, uint8_t lod, uint8_t band, uint32_t first, uint32_t count) {
		FoliageDraw d;
		d.prototype = prototype;
		d.lod = lod;
		d.band = band;
		d.firstInstance = first;
		d.instanceCount = count;
		return d;
	};
	std::vector<FoliageDraw> draws = {
		draw(1, 0, 0, 100, 5),
		draw(0, 0, 0, 0, 3),
		draw(1, 1, 1, 200, 4),
		draw(1, 0, 0, 300, 2),
		draw(0, 0, 0, 50, 0),	 // empty: dropped
		draw(0, FOLIAGE_IMPOSTOR_LOD, 2, 60, 7),
		draw(0, 0, 0, 70, 1),
	};
	const std::vector<FoliageDrawBatch> batches = foliage::batchDraws(draws);
	ASSERT_EQ(draws.size(), 6u);
	ASSERT_EQ(batches.size(), 4u);
	uint32_t covered = 0;
	for (const FoliageDrawBatch& batch : batches) {
		ASSERT_GT(batch.count, 0u);
		EXPECT_EQ(batch.first, covered);
		for (uint32_t i = batch.first; i < batch.first + batch.count; i++) {
			EXPECT_EQ(draws[i].prototype, draws[batch.first].prototype);
			EXPECT_EQ(draws[i].lod, draws[batch.first].lod);
			EXPECT_EQ(draws[i].band, draws[batch.first].band);
		}
		covered += batch.count;
	}
	EXPECT_EQ(covered, draws.size());
	// Stable: chunks keep their original order inside a batch.
	EXPECT_EQ(draws[0].firstInstance, 0u);
	EXPECT_EQ(draws[1].firstInstance, 70u);
	EXPECT_EQ(batches[0].count, 2u);
	std::vector<FoliageDraw> none;
	EXPECT_TRUE(foliage::batchDraws(none).empty());
}

TEST(FoliagePrototype, DerivesBoundsAndChunkSizeAndValidates) {
	auto prototype = bushPrototype();
	EXPECT_EQ(prototype->getLodCount(), 1u);
	EXPECT_NEAR(prototype->getHeight(), 1.0f, 1e-5f);
	EXPECT_EQ(prototype->getChunkSize(), 16.0f);
	auto tree = FoliagePrototype::fromMeshes({gridMesh(4, 12.0f)});
	EXPECT_EQ(tree->getChunkSize(), 64.0f);

	EXPECT_THROW(FoliagePrototype::fromMeshes({}), std::invalid_argument);
	EXPECT_THROW(prototype->setDensityFalloff(50.0f, 10.0f, 0.5f), std::invalid_argument);
	EXPECT_THROW(prototype->setDensityFalloff(10.0f, 50.0f, 0.0f), std::invalid_argument);
	EXPECT_THROW(prototype->setImpostorFrameSize(100), std::invalid_argument);
	EXPECT_THROW(prototype->setCollision(FoliageCollisionKind::Capsule, 1.0f, 1.0f),
			std::invalid_argument);
	EXPECT_THROW(prototype->addLodMeshes({gridMesh(2)}, prototype->getLodScreenSize(0) * 2.0f),
			std::invalid_argument);
	EXPECT_THROW(prototype->getLodMeshes(3), std::out_of_range);
	EXPECT_THROW(prototype->generateLods(0), std::invalid_argument);
	EXPECT_THROW(prototype->generateLods(FOLIAGE_MAX_LODS + 1), std::invalid_argument);
}

TEST(FoliagePrototype, CollidesWithItsOwnTrianglesOnRequest) {
	PhysicsServer physics;	// collision shapes need its allocator
	auto prototype = bushPrototype();
	EXPECT_EQ(prototype->getCollisionMesh(), nullptr);
	prototype->setCollision(FoliageCollisionKind::Mesh, 0.0f, 0.0f);
	ASSERT_NE(prototype->getCollisionMesh(), nullptr);
	EXPECT_TRUE(prototype->getCollisionMesh()->containsTriangleMesh());
	EXPECT_FALSE(prototype->hasCollisionCapsule());
	prototype->setCollision(FoliageCollisionKind::Capsule, 0.3f, 2.0f);
	EXPECT_EQ(prototype->getCollisionMesh(), nullptr);
	EXPECT_TRUE(prototype->hasCollisionCapsule());
}

TEST(FoliagePrototype, GeneratedLevelsSimplifyProgressively) {
	auto prototype = bushPrototype();
	const uint64_t revision = prototype->getRevision();
	EXPECT_EQ(prototype->generateLods(4), 4u);
	EXPECT_GT(prototype->getRevision(), revision);
	uint32_t previous = prototype->getLodTriangleCount(0);
	EXPECT_EQ(previous, 512u);
	for (uint32_t level = 1; level < 4; level++) {
		const uint32_t triangles = prototype->getLodTriangleCount(level);
		EXPECT_LT(triangles, previous) << "level " << level;
		EXPECT_LT(prototype->getLodScreenSize(level), prototype->getLodScreenSize(level - 1));
		previous = triangles;
	}
	EXPECT_EQ(foliage::simplifyMesh(gridMesh(1), 0.5f)->getIndexBuffer()->getBufferSize(), 6u);
	EXPECT_THROW(foliage::simplifyMesh(gridMesh(4), 0.0f), std::invalid_argument);
}

TEST(FoliageLodGenerator, FacetedMeshesSimplifyToFlatShadedLevels) {
	auto source = facetedGridMesh(16);
	ASSERT_TRUE(everyTriangleFlat(*source));
	const uint32_t before = foliage::triangleCount(*source);
	auto level = foliage::simplifyMesh(source, 0.25f);
	ASSERT_NE(level, source);
	const uint32_t after = foliage::triangleCount(*level);
	// Split corners would block topology-aware collapse; welding lets it reach the target.
	EXPECT_GT(after, 0u);
	EXPECT_LE(after, before / 2);
	EXPECT_TRUE(everyTriangleFlat(*level));
	EXPECT_EQ(level->getMaterial(), source->getMaterial());
	// The simplified surface stays within the source's extent.
	const float* p = level->getVertexBuffer()->m_pData.get();
	for (size_t i = 0; i < level->getVertexBuffer()->getBufferSize(); i += 3) {
		EXPECT_GE(p[i], -0.5f - 1e-4f);
		EXPECT_LE(p[i], 0.5f + 1e-4f);
		EXPECT_GE(p[i + 2], -0.5f - 1e-4f);
		EXPECT_LE(p[i + 2], 0.5f + 1e-4f);
	}
}

TEST(FoliageLodGenerator, QuadsThatAreNotPlanarStillSimplifyFlatShaded) {
	// Both triangles of a cell carry the quad's normal, as OBJ quads do, so
	// neither matches its own face normal exactly.
	auto faceted = facetedGridMesh(16);
	const float* p = faceted->getVertexBuffer()->m_pData.get();
	const float* n = faceted->getNormalBuffer()->m_pData.get();
	const size_t count = faceted->getVertexBuffer()->getBufferSize();
	std::vector<float> positions(p, p + count), normals(count);
	std::vector<uint32_t> indices(count / 3);
	for (size_t i = 0; i < indices.size(); i++) indices[i] = static_cast<uint32_t>(i);
	for (size_t cell = 0; cell < count; cell += 18) {
		const Vector3 first(n[cell], n[cell + 1], n[cell + 2]);
		const Vector3 second(n[cell + 9], n[cell + 10], n[cell + 11]);
		const Vector3 shared = glm::normalize(first + second);
		for (size_t v = cell; v < cell + 18; v += 3) {
			normals[v] = shared.x;
			normals[v + 1] = shared.y;
			normals[v + 2] = shared.z;
		}
	}
	auto source = createMeshFromArrays(positions, indices, std::make_shared<Material>(), normals);
	ASSERT_FALSE(everyTriangleFlat(*source));
	auto level = foliage::simplifyMesh(source, 0.5f);
	ASSERT_NE(level, source);
	EXPECT_LT(foliage::triangleCount(*level), foliage::triangleCount(*source));
	EXPECT_TRUE(everyTriangleFlat(*level));
}

TEST(FoliageLodGenerator, SmoothMeshesKeepTheirVertexStreams) {
	auto source = gridMesh(16);
	auto level = foliage::simplifyMesh(source, 0.25f);
	ASSERT_NE(level, source);
	EXPECT_EQ(level->getVertexBuffer()->getBufferSize(), source->getVertexBuffer()->getBufferSize());
	EXPECT_LT(foliage::triangleCount(*level), foliage::triangleCount(*source));
}

TEST(FoliageLodGenerator, PartialTrianglesAreLeftUnchanged) {
	// An imported line record leaves two stray indices after the triangles.
	auto source = gridMesh(4);
	const size_t count = source->getIndexBuffer()->getBufferSize() + 2;
	auto indices = std::make_unique<uint32_t[]>(count);
	std::memcpy(indices.get(), source->getIndexBuffer()->m_pData.get(), (count - 2) * sizeof(uint32_t));
	indices[count - 2] = 0;
	indices[count - 1] = 1;
	const size_t floats = source->getVertexBuffer()->getBufferSize();
	auto positions = std::make_unique<float[]>(floats);
	std::memcpy(positions.get(), source->getVertexBuffer()->m_pData.get(), floats * sizeof(float));
	MeshBuilder builder;
	builder.setIndexBuffer(BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
								   .data(std::move(indices), count)
								   .build())
			.setVertexBuffer(BufferBuilder<float>(BUFFER_STAGED | BUFFER_ARRAY)
							.data(std::move(positions), floats)
							.build())
			.setMaterial(std::make_shared<Material>());
	std::shared_ptr<Mesh> partial = builder.build();
	EXPECT_EQ(foliage::simplifyMesh(partial, 0.5f), partial);
}

TEST(FoliageMaterial, DefaultsToMaskedDoubleSidedSurfaces) {
	auto material = FoliageMaterial::create(
			FoliageMaterial::kGrassVertexShader, FoliageMaterial::kDefaultFragmentShader);
	EXPECT_EQ(material->getBlendMode(), BlendMode::Masked);
	EXPECT_TRUE(material->isDoubleSided());
	EXPECT_EQ(material->getVertexShaderPath(), FoliageMaterial::kGrassVertexShader);
	EXPECT_THROW(
			FoliageMaterial("", FoliageMaterial::kDefaultFragmentShader), std::invalid_argument);
}

// -------------------------------------------------------------- system

TEST(FoliageSystem, AddsGroupsAndRemovesInstances) {
	FoliageSystem system;
	const uint32_t id = system.addPrototype(bushPrototype());
	EXPECT_THROW(system.addPrototype(nullptr), std::invalid_argument);
	EXPECT_THROW(system.addInstances(7, instanceAt(0, 0)), std::out_of_range);
	EXPECT_THROW(system.addInstances(id, {1.0f, 2.0f}), std::invalid_argument);

	std::vector<float> packed;
	for (int i = 0; i < 100; i++) {
		const std::vector<float> one =
				instanceAt(static_cast<float>(i % 10) * 5.0f, static_cast<float>(i / 10) * 5.0f);
		packed.insert(packed.end(), one.begin(), one.end());
	}
	const uint32_t first = system.addInstances(id, packed);
	EXPECT_EQ(first, 0u);
	EXPECT_EQ(system.getInstanceCount(id), 100u);
	EXPECT_EQ(system.getChunkCount(id), 9u);  // 0 to 45 m on each axis, 16 m chunks
	EXPECT_EQ(system.addInstance(id, Vector3(1.0f, 0.0f, 1.0f), 0.0f, 1.0f), 100u);

	EXPECT_EQ(system.getInstancePosition(id, 11), Vector3(5.0f, 0.0f, 5.0f));
	EXPECT_TRUE(system.removeInstance(id, 11));
	EXPECT_FALSE(system.removeInstance(id, 11));
	EXPECT_THROW(system.getInstancePosition(id, 11), std::out_of_range);
	EXPECT_EQ(system.getInstanceCount(id), 100u);

	EXPECT_EQ(system.countInstancesInRadius(Vector3(0.0f, 50.0f, 0.0f), 5.5f), 4u);
	EXPECT_EQ(system.removeInstancesInRadius(Vector3(0.0f, 50.0f, 0.0f), 5.5f), 4u);
	EXPECT_EQ(system.removeInstancesInSphere(Vector3(45.0f, 0.0f, 45.0f), 0.1f), 1u);
	EXPECT_EQ(system.getTotalInstanceCount(), 95u);
	EXPECT_EQ(system.getInstances(id).size(), 95u * FOLIAGE_INSTANCE_FLOATS);

	system.clearInstances(id);
	EXPECT_EQ(system.getInstanceCount(id), 0u);
	EXPECT_EQ(system.getChunkCount(id), 0u);
	system.removePrototype(id);
	EXPECT_THROW(system.getPrototype(id), std::out_of_range);
	EXPECT_EQ(system.prototypeOrNull(id), nullptr);
}

TEST(FoliageSystem, GpuLayoutKeepsEveryChunkSortedByRank) {
	FoliageSystem system;
	const uint32_t id = system.addPrototype(bushPrototype());
	std::vector<float> packed;
	for (int i = 0; i < 2000; i++) {
		const std::vector<float> one =
				instanceAt(static_cast<float>(i % 40) * 1.3f, static_cast<float>(i / 40) * 1.3f);
		packed.insert(packed.end(), one.begin(), one.end());
	}
	system.addInstances(id, packed);
	const uint64_t revision = system.gpuRevision(id);
	const std::vector<FoliageInstanceGpu> gpu = system.gpuInstances(id);
	ASSERT_EQ(gpu.size(), 2000u);
	EXPECT_NE(system.gpuRevision(id), 0u);
	// Every chunk's run is rank-sorted: within a run, ranks never decrease.
	size_t descents = 0;
	for (size_t i = 1; i < gpu.size(); i++) {
		if (foliage::halfToFloat(gpu[i].scaleRank[1]) <
				foliage::halfToFloat(gpu[i - 1].scaleRank[1])) {
			descents++;
		}
	}
	EXPECT_LT(descents, system.getChunkCount(id));	// only at chunk boundaries
	system.removeInstance(id, 5);
	EXPECT_NE(system.gpuRevision(id), revision);
	// The edited chunk keeps its range; the freed record reads as scale 0.
	const std::vector<FoliageInstanceGpu> edited = system.gpuInstances(id);
	EXPECT_EQ(std::count_if(edited.begin(), edited.end(),
					  [](const FoliageInstanceGpu& record) { return record.scaleRank[0] != 0; }),
			1999);
}

TEST(FoliageSystem, EditsUploadOnlyTheTouchedChunks) {
	FoliageSystem system;
	const uint32_t id = system.addPrototype(bushPrototype());
	std::vector<float> packed;
	for (int i = 0; i < 4096; i++) {
		const std::vector<float> one =
				instanceAt(static_cast<float>(i % 64) * 2.0f, static_cast<float>(i / 64) * 2.0f);
		packed.insert(packed.end(), one.begin(), one.end());
	}
	system.addInstances(id, packed);
	// A stand-in for the GPU buffer, kept current through the change stream.
	std::vector<FoliageInstanceGpu> buffer(system.gpuCapacity(id));
	uint32_t uploaded = 0;
	const auto upload = [&](uint32_t offset, const FoliageInstanceGpu* records, uint32_t count) {
		ASSERT_LE(offset + count, buffer.size());
		std::copy(records, records + count, buffer.begin() + offset);
		uploaded += count;
	};
	// A small budget spreads the upload over calls, in whole chunks.
	uint32_t budget = 100;
	EXPECT_FALSE(system.flushGpuChanges(id, upload, budget));
	EXPECT_EQ(budget, 0u);
	EXPECT_GE(uploaded, 100u);
	EXPECT_LT(uploaded, 4096u);
	uint32_t unlimited = std::numeric_limits<uint32_t>::max();
	EXPECT_TRUE(system.flushGpuChanges(id, upload, unlimited));
	EXPECT_EQ(uploaded, 4096u);

	uploaded = 0;
	EXPECT_TRUE(system.flushGpuChanges(id, upload, unlimited));
	EXPECT_EQ(uploaded, 0u);  // nothing changed

	const uint32_t added = system.addInstance(id, Vector3(8.0f, 0.0f, 8.0f), 0.0f, 1.0f);
	buffer.resize(system.gpuCapacity(id));
	EXPECT_TRUE(system.flushGpuChanges(id, upload, unlimited));
	EXPECT_EQ(uploaded, 65u);  // one 16 m chunk of 8 x 8 instances, plus one

	EXPECT_TRUE(system.removeInstance(id, added));
	EXPECT_GT(system.removeInstancesInRadius(Vector3(100.0f, 0.0f, 100.0f), 30.0f), 100u);
	buffer.resize(system.gpuCapacity(id));
	EXPECT_TRUE(system.flushGpuChanges(id, upload, unlimited));
	const std::vector<FoliageInstanceGpu> image = system.gpuInstances(id);
	ASSERT_EQ(image.size(), buffer.size());
	for (size_t i = 0; i < image.size(); i++) {
		if (image[i].scaleRank[0] == 0) continue;  // free record: contents do not matter
		EXPECT_EQ(image[i].id, buffer[i].id) << "record " << i;
	}
}

TEST(RangeAllocator, ReusesMergesAndShrinks) {
	RangeAllocator ranges;
	const uint32_t a = ranges.allocate(10);
	const uint32_t b = ranges.allocate(20);
	const uint32_t c = ranges.allocate(30);
	EXPECT_EQ(ranges.capacity(), 60u);
	ranges.release(a, 10);
	ranges.release(b, 20);
	EXPECT_EQ(ranges.freeRangeCount(), 1u);	 // merged
	EXPECT_EQ(ranges.allocate(25), 0u);
	EXPECT_THROW(ranges.release(26, 2), std::logic_error);	// already free
	ranges.release(c, 30);
	EXPECT_EQ(ranges.capacity(), 25u);	// the free tail is given back
	EXPECT_EQ(ranges.freeRangeCount(), 0u);
}

TEST(FoliageSystem, DrawListsCoverEveryVisibleKeptInstance) {
	FoliageSystem system;
	auto prototype = bushPrototype();
	prototype->generateLods(2);
	prototype->setDensityFalloff(10.0f, 60.0f, 0.35f);
	prototype->setMaxDrawDistance(150.0f);
	const uint32_t id = system.addPrototype(prototype);
	std::vector<float> packed;
	for (int z = 0; z < 120; z++) {
		for (int x = 0; x < 120; x++) {
			const std::vector<float> one = instanceAt(
					static_cast<float>(x) * 2.0f - 120.0f, static_cast<float>(z) * 2.0f - 120.0f);
			packed.insert(packed.end(), one.begin(), one.end());
		}
	}
	system.addInstances(id, packed);
	const FoliageView view = cameraView(Vector3(0.0f, 2.0f, 0.0f), Vector3(1.0f, 1.5f, 0.3f));
	std::vector<FoliageDraw> draws;
	CullingStats stats;
	system.buildDrawList(view, {false}, draws, &stats);
	ASSERT_FALSE(draws.empty());
	EXPECT_GT(stats.foliageChunksTested, 0u);
	EXPECT_EQ(stats.foliageChunksDrawn, draws.size());

	// Reconstruct, per GPU instance, which draws would reach it.
	const std::vector<FoliageInstanceGpu> gpu = system.gpuInstances(id);
	std::vector<std::vector<const FoliageDraw*>> reaching(gpu.size());
	for (const FoliageDraw& draw : draws) {
		for (uint32_t i = 0; i < draw.instanceCount; i++)
			reaching[draw.firstInstance + i].push_back(&draw);
	}
	const float crossfade = prototype->getCrossfadeWidth();
	// Without an impostor, instances vanish past the last level's band.
	const float reach =
			foliage::lodBands(*prototype, view.projectionScale, false, false).back().farDistance;
	uint32_t checked = 0;
	for (size_t i = 0; i < gpu.size(); i++) {
		const Vector3 position(gpu[i].position[0], gpu[i].position[1], gpu[i].position[2]);
		const float distance = glm::length(position - view.cameraPosition);
		const float rank = foliage::halfToFloat(gpu[i].scaleRank[1]);
		const float kept = foliage::densityAt(distance, 10.0f, 60.0f, 0.35f);
		AABB point;
		point.expand(position);
		point.expand(position + Vector3(0.0f, 1.0f, 0.0f));
		if (rank >= kept || distance > reach || !view.frustum.intersects(point)) continue;
		// The shader keeps it: some draw of a band containing its distance must reach it.
		const bool covered =
				std::any_of(reaching[i].begin(), reaching[i].end(), [&](const FoliageDraw* d) {
					const float start = d->bandNear <= 0.0f ? 0.0f : d->bandNear - crossfade;
					return distance >= start - 1e-3f && distance <= d->bandFar + 1e-3f;
				});
		EXPECT_TRUE(covered) << "instance " << i << " at " << distance << " m is missing";
		checked++;
	}
	EXPECT_GT(checked, 100u);

	// Behind the camera nothing is drawn.
	std::vector<FoliageDraw> behind;
	system.buildDrawList(cameraView(Vector3(0.0f, 2.0f, 200.0f), Vector3(0.0f, 2.0f, 400.0f)),
			{false}, behind, nullptr);
	EXPECT_TRUE(behind.empty());

	// Shadow views skip prototypes that cast none.
	prototype->setCastShadows(false);
	FoliageView shadow = view;
	shadow.shadow = true;
	std::vector<FoliageDraw> shadowDraws;
	system.buildDrawList(shadow, {false}, shadowDraws, nullptr);
	EXPECT_TRUE(shadowDraws.empty());
}

TEST(FoliageSystem, InstancesLeanWithTheSlopeByTheirAlignment) {
	FoliageSystem system;
	const uint32_t id = system.addPrototype(bushPrototype());
	// The ground rises as steeply as it runs along +x: its normal is (-1, 1, 0).
	const std::vector<float> packed = {0, 0, 0, 0, 1, 0, 1, 0, 50, 0, 0, 0, 1, 0, 0, 0};
	system.addInstancesOnSlopes(id, packed, {1, 0, 1, 0});
	system.addInstances(id, packed);
	// Rays from above at the plants' tips: the first leans over, the rest stand.
	const auto struck = [&system](float x, float y) {
		return system.raycast(Vector3(x, y, -5), Vector3(0, 0, 1), 10).has_value();
	};
	EXPECT_TRUE(struck(-1.0f, 0.4f));
	EXPECT_FALSE(struck(49.0f, 0.4f));
	EXPECT_THROW(system.addInstancesOnSlopes(id, packed, {1, 0}), std::invalid_argument);
	EXPECT_THROW(system.addInstancesOnSlopes(id, packed, {1, 0, INFINITY, 0}),
			std::invalid_argument);
}

TEST(FoliageSystem, RaycastFindsTheNearestInstance) {
	FoliageSystem system;
	auto prototype = bushPrototype();
	prototype->setCollision(FoliageCollisionKind::Capsule, 0.3f, 2.0f);
	const uint32_t id = system.addPrototype(prototype);
	system.addInstances(id, instanceAt(10.0f, 0.0f));
	system.addInstances(id, instanceAt(20.0f, 0.0f));
	const auto hit = system.raycast(Vector3(0.0f, 1.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), 100.0f);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->instanceId, 0u);
	EXPECT_NEAR(hit->distance, 9.7f, 1e-3f);
	EXPECT_FALSE(system.raycast(Vector3(0.0f, 1.0f, 0.0f), Vector3(1.0f, 0.0f, 0.0f), 5.0f));
	EXPECT_FALSE(system.raycast(Vector3(0.0f, 1.0f, 5.0f), Vector3(1.0f, 0.0f, 0.0f), 100.0f));
	EXPECT_THROW(system.raycast(Vector3(0.0f), Vector3(0.0f), 1.0f), std::invalid_argument);
}

TEST(FoliageSystem, ScattersDeterministicallyOnTerrain) {
	auto field = std::make_shared<HeightField>(65, 65, 1.0f);
	TerrainSettings settings;
	settings.collision = false;
	TerrainComponent terrain(field, TerrainMaterial::create(16), settings);
	FoliageScatterSettings scatter;
	scatter.density = 2.0f;
	scatter.seed = 7;

	FoliageSystem a;
	const uint32_t idA = a.addPrototype(bushPrototype());
	const uint32_t placed = a.scatterOnTerrain(&terrain, idA, scatter);
	EXPECT_NEAR(static_cast<float>(placed), 64.0f * 64.0f * 2.0f, 64.0f * 64.0f * 0.1f);
	FoliageSystem b;
	const uint32_t idB = b.addPrototype(bushPrototype());
	EXPECT_EQ(b.scatterOnTerrain(&terrain, idB, scatter), placed);
	EXPECT_EQ(a.getInstances(idA), b.getInstances(idB));

	FoliageSystem c;
	const uint32_t idC = c.addPrototype(bushPrototype());
	scatter.seed = 8;
	c.scatterOnTerrain(&terrain, idC, scatter);
	EXPECT_NE(a.getInstances(idA), c.getInstances(idC));

	// Height rules and the cap.
	FoliageSystem d;
	const uint32_t idD = d.addPrototype(bushPrototype());
	scatter.minHeight = 1.0f;
	EXPECT_EQ(d.scatterOnTerrain(&terrain, idD, scatter), 0u);
	scatter.minHeight = -1.0e9f;
	scatter.maxInstances = 100;
	EXPECT_EQ(d.scatterOnTerrain(&terrain, idD, scatter), 100u);

	scatter.density = 0.0f;
	EXPECT_THROW(d.scatterOnTerrain(&terrain, idD, scatter), std::invalid_argument);
	EXPECT_THROW(d.scatterOnTerrain(nullptr, idD, FoliageScatterSettings{}), std::invalid_argument);
}

TEST(FoliageSystem, SaveRefusesInMemoryPrototypes) {
	FoliageSystem system;
	system.addPrototype(bushPrototype());
	EXPECT_THROW(system.saveToFile(tempPath("refused.foliage.bird")), std::logic_error);
}

TEST(FoliageSystem, ValidatesSettings) {
	FoliageSystem system;
	EXPECT_THROW(system.setCollisionRadius(-1.0f), std::invalid_argument);
	EXPECT_THROW(system.setTrampleExtent(1.0f), std::invalid_argument);
	EXPECT_THROW(system.setTrampleRecoveryTime(0.0f), std::invalid_argument);
	system.setTrampleEnabled(true);
	EXPECT_TRUE(system.isTrampleEnabled());
	EXPECT_THROW(system.removeInstancesInSphere(Vector3(0.0f), -1.0f), std::invalid_argument);
}

// ------------------------------------------------------------- package

TEST(FoliagePackage, RoundTripsAndRejectsCorruption) {
	format::FoliageFileData data;
	data.collisionRadius = 90.0f;
	data.trampleEnabled = true;
	format::FoliageFilePrototype grass;
	grass.lod0Path = "assets/models/grass.glb";
	grass.name = "grass";
	grass.lods = {{"", 0.1f}, {"assets/models/grass_lod1.glb", 0.05f}};
	grass.materialVertex = FoliageMaterial::kGrassVertexShader;
	grass.materialFragment = FoliageMaterial::kDefaultFragmentShader;
	grass.material.baseColor = Vector4(0.1f, 0.4f, 0.05f, 1.0f);
	grass.material.roughness = 0.85f;
	grass.densityFloor = 0.35f;
	grass.impostorMode = 1;
	grass.nextId = 3;
	for (uint32_t id = 0; id < 3; id++) {
		FoliageInstance instance;
		instance.position = Vector3(static_cast<float>(id), 0.5f, -1.0f);
		instance.scale = 1.0f + id;
		instance.id = id;
		grass.instances.push_back(instance);
	}
	data.prototypes.push_back(grass);
	data.prototypes.push_back(format::FoliageFilePrototype{});	// a removed slot

	const std::string path = tempPath("roundtrip.foliage.bird");
	format::writeFoliageFile(path, data);
	const format::FoliageFileData read = format::readFoliageFile(path);
	EXPECT_EQ(read.collisionRadius, 90.0f);
	EXPECT_TRUE(read.trampleEnabled);
	ASSERT_EQ(read.prototypes.size(), 2u);
	EXPECT_TRUE(read.prototypes[1].lod0Path.empty());
	const format::FoliageFilePrototype& back = read.prototypes[0];
	EXPECT_EQ(back.lods.size(), 2u);
	EXPECT_EQ(back.lods[1].path, "assets/models/grass_lod1.glb");
	EXPECT_EQ(back.materialVertex, FoliageMaterial::kGrassVertexShader);
	EXPECT_EQ(back.densityFloor, 0.35f);
	EXPECT_EQ(back.material.baseColor, grass.material.baseColor);
	EXPECT_EQ(back.material.roughness, 0.85f);
	ASSERT_EQ(back.instances.size(), 3u);
	EXPECT_EQ(back.instances[2].scale, 3.0f);
	EXPECT_EQ(back.instances[2].rank,
			foliage::halfToFloat(foliage::floatToHalf(foliage::rankFromId(2))));

	// Truncation, trailing bytes and a bad magic are refused.
	std::ifstream in(path, std::ios::binary);
	std::vector<char> bytes((std::istreambuf_iterator<char>(in)), {});
	in.close();
	auto writeBytes = [&](const std::vector<char>& b) {
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		out.write(b.data(), static_cast<std::streamsize>(b.size()));
	};
	writeBytes(std::vector<char>(bytes.begin(), bytes.end() - 3));
	EXPECT_THROW(format::readFoliageFile(path), std::runtime_error);
	std::vector<char> longer = bytes;
	longer.push_back(0);
	writeBytes(longer);
	EXPECT_THROW(format::readFoliageFile(path), std::runtime_error);
	std::vector<char> wrong = bytes;
	wrong[0] = 'X';
	writeBytes(wrong);
	EXPECT_THROW(format::readFoliageFile(path), std::runtime_error);
	EXPECT_THROW(format::readFoliageFile(tempPath("missing.foliage.bird")), std::runtime_error);
	std::remove(path.c_str());
}

// ------------------------------------------------------------ impostor

TEST(ImpostorAtlas, FrameDirectionsCoverTheirModes) {
	EXPECT_EQ(impostor::framesPerSide(FoliageImpostorMode::Billboard), 4u);
	EXPECT_EQ(impostor::framesPerSide(FoliageImpostorMode::Octahedral), 8u);
	std::set<std::pair<int, int>> azimuths;
	for (uint32_t y = 0; y < 4; y++) {
		for (uint32_t x = 0; x < 4; x++) {
			const Vector3 d = impostor::frameDirection(FoliageImpostorMode::Billboard, x, y);
			EXPECT_NEAR(glm::length(d), 1.0f, 1e-5f);
			EXPECT_EQ(d.y, 0.0f);
			azimuths.insert({static_cast<int>(std::lround(d.x * 100)),
					static_cast<int>(std::lround(d.z * 100))});
		}
	}
	EXPECT_EQ(azimuths.size(), 16u);
	for (uint32_t y = 0; y < 8; y++) {
		for (uint32_t x = 0; x < 8; x++) {
			const Vector3 d = impostor::frameDirection(FoliageImpostorMode::Octahedral, x, y);
			EXPECT_NEAR(glm::length(d), 1.0f, 1e-5f);
			EXPECT_GE(d.y, -1e-6f);
			const Vector2 uv = impostor::hemiOctEncode(d);
			EXPECT_NEAR(uv.x, x / 7.0f, 1e-4f);
			EXPECT_NEAR(uv.y, y / 7.0f, 1e-4f);
		}
	}
	EXPECT_THROW(impostor::frameDirection(FoliageImpostorMode::None, 0, 0), std::invalid_argument);
	EXPECT_THROW(impostor::frameDirection(FoliageImpostorMode::Billboard, 4, 0), std::out_of_range);
}

TEST(ImpostorAtlas, CacheFilesRoundTrip) {
	ImpostorAtlas atlas;
	atlas.mode = FoliageImpostorMode::Octahedral;
	atlas.framesPerSide = 8;
	atlas.frameSize = 8;
	atlas.center = Vector3(0.0f, 1.5f, 0.0f);
	atlas.radius = 2.0f;
	atlas.albedo.assign(64 * 64 * 4, 7);
	atlas.normal.assign(64 * 64 * 4, 9);
	const std::string path = tempPath("atlas.impostor.bird");
	impostor::writeFile(path, atlas);
	const auto read = impostor::readFile(path);
	ASSERT_TRUE(read.has_value());
	EXPECT_EQ(read->mode, FoliageImpostorMode::Octahedral);
	EXPECT_EQ(read->center, atlas.center);
	EXPECT_EQ(read->albedo, atlas.albedo);
	EXPECT_EQ(read->normal, atlas.normal);
	EXPECT_FALSE(impostor::readFile(tempPath("nothing.impostor.bird")).has_value());
	EXPECT_EQ(impostor::cachePath("a.glb", FoliageImpostorMode::Billboard, 128),
			"a.glb.impostor.bb128.bird");
	atlas.normal.pop_back();
	EXPECT_THROW(impostor::writeFile(path, atlas), std::invalid_argument);
	std::remove(path.c_str());
}

// -------------------------------------------------- brush and interactor

TEST(FoliageBrush, PaintsTowardTheTargetDensityAndErases) {
	auto field = std::make_shared<HeightField>(65, 65, 1.0f);
	TerrainSettings settings;
	settings.collision = false;
	TerrainComponent terrain(field, TerrainMaterial::create(16), settings);
	FoliageSystem system;
	FoliageBrush brush;
	brush.settings().prototypeId = system.addPrototype(bushPrototype());
	brush.settings().radius = 4.0f;
	brush.settings().density = 2.0f;
	brush.settings().flow = 1.0f;
	const Vector3 center(32.0f, 0.0f, 32.0f);
	for (int frame = 0; frame < 200; frame++) brush.paint(system, terrain, center, 1.0f / 30.0f);
	const float target = 3.14159265f * 16.0f * 2.0f;
	const uint32_t painted = system.countInstancesInRadius(center, 4.0f);
	EXPECT_GE(painted, static_cast<uint32_t>(target * 0.95f));
	EXPECT_LE(painted, static_cast<uint32_t>(target) + 1u);
	EXPECT_EQ(brush.erase(system, center + Vector3(0.0f, 10.0f, 0.0f)), painted);
	EXPECT_EQ(system.getTotalInstanceCount(), 0u);
}

TEST(FoliageInteractor, ValidatesAndRegistersWhileInitialized) {
	EXPECT_THROW(FoliageInteractor(0.0f, 1.0f), std::invalid_argument);
	EXPECT_THROW(FoliageInteractor(1.0f, -1.0f), std::invalid_argument);
	const size_t before = FoliageInteractor::all().size();
	{
		FoliageInteractor interactor(2.0f, 0.5f);
		interactor.init();
		EXPECT_EQ(FoliageInteractor::all().size(), before + 1);
		interactor.setOffset(Vector3(0.0f, 1.0f, 0.0f));
		EXPECT_EQ(interactor.getWorldCenter(), Vector3(0.0f, 1.0f, 0.0f));
	}
	EXPECT_EQ(FoliageInteractor::all().size(), before);
}
