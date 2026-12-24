#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

#include "navigation/NavMesh.h"
#include "navigation/NavServer.h"
#include "navigation/NavWorld.h"
#include "physics/CollisionShape.h"
#include "physics/PhysicsServer.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "renders/generic/ShaderMaterial.h"
#include "scene/Scene.h"
#include "terrain/HeightField.h"
#include "terrain/HeightmapFormat.h"
#include "terrain/TerrainComponent.h"
#include "terrain/TerrainFormat.h"
#include "terrain/TerrainLod.h"
#include "terrain/TerrainMaterial.h"
#include "terrain/TerrainMesher.h"
#include "terrain/TerrainNoise.h"
#include "terrain/TerrainSplatMap.h"

using namespace bird;

namespace {

/** A field whose height is a plane: h = ax * x + az * z (local meters). */
HeightField planeField(uint32_t width, uint32_t depth, float spacing, float ax, float az) {
	HeightField field(width, depth, spacing);
	for (uint32_t z = 0; z < depth; z++) {
		for (uint32_t x = 0; x < width; x++) {
			field.setSample(x, z, ax * x * spacing + az * z * spacing);
		}
	}
	return field;
}

/** Signed XZ area of emitted triangle (a, b, c) in grid units; > 0 faces up (+Y). */
float signedAreaFromAbove(uint32_t a, uint32_t b, uint32_t c, uint32_t side) {
	const float ax = static_cast<float>(a % side), az = static_cast<float>(a / side);
	const float bx = static_cast<float>(b % side), bz = static_cast<float>(b / side);
	const float cx = static_cast<float>(c % side), cz = static_cast<float>(c / side);
	// Half the y component of the front-face normal (b - a) x (c - a).
	return 0.5f * ((bz - az) * (cx - ax) - (bx - ax) * (cz - az));
}

}  // namespace

// ---------------------------------------------------------------- formats

TEST(HeightmapFormat, RoundTripsAndRejectsCorruptData) {
	format::HeightmapFileData data;
	data.width = 3;
	data.depth = 2;
	data.samples = {0, 100, 65535, 7, 8, 9};
	const std::vector<uint8_t> bytes = format::writeHeightmap(data);
	const format::HeightmapFileData read = format::readHeightmap(bytes.data(), bytes.size(), "t");
	EXPECT_EQ(read.width, 3u);
	EXPECT_EQ(read.depth, 2u);
	EXPECT_EQ(read.samples, data.samples);

	std::vector<uint8_t> truncated(bytes.begin(), bytes.end() - 1);
	EXPECT_THROW(format::readHeightmap(truncated.data(), truncated.size(), "t"),
				 std::runtime_error);
	std::vector<uint8_t> badMagic = bytes;
	badMagic[0] = 'X';
	EXPECT_THROW(format::readHeightmap(badMagic.data(), badMagic.size(), "t"),
				 std::runtime_error);
	data.samples.pop_back();
	EXPECT_THROW(format::writeHeightmap(data), std::invalid_argument);
}

// ---------------------------------------------------------------- height field

TEST(HeightField, BilinearHeightAndClamping) {
	HeightField field(3, 3, 2.0f);
	field.setSample(1, 1, 4.0f);
	EXPECT_FLOAT_EQ(field.getHeightAt(2.0f, 2.0f), 4.0f);  // on the sample
	EXPECT_FLOAT_EQ(field.getHeightAt(1.0f, 2.0f), 2.0f);  // halfway along X
	EXPECT_FLOAT_EQ(field.getHeightAt(1.0f, 1.0f), 1.0f);  // cell center: mean of 4
	EXPECT_FLOAT_EQ(field.getHeightAt(-50.0f, 2.0f), 0.0f);	 // clamped to the edge
	EXPECT_FLOAT_EQ(field.getSizeX(), 4.0f);
	EXPECT_THROW(field.setSample(3, 0, 1.0f), std::out_of_range);
	EXPECT_THROW(HeightField(1, 4, 1.0f), std::invalid_argument);
	EXPECT_THROW(HeightField(4, 4, 0.0f), std::invalid_argument);
}

TEST(HeightField, NormalsFollowTheSurfaceSlope) {
	const HeightField flat(5, 5, 1.0f, 3.0f);
	EXPECT_NEAR(flat.getNormalAt(2.0f, 2.0f).y, 1.0f, 1e-6f);

	// h = x: a 45 degree ramp rising toward +X, so the normal leans to -X.
	const HeightField ramp = planeField(9, 9, 1.0f, 1.0f, 0.0f);
	const Vector3 n = ramp.getNormalAt(4.0f, 4.0f);
	const float inv = 1.0f / std::sqrt(2.0f);
	EXPECT_NEAR(n.x, -inv, 1e-5f);
	EXPECT_NEAR(n.y, inv, 1e-5f);
	EXPECT_NEAR(n.z, 0.0f, 1e-5f);
	// Edge samples use one-sided differences and stay exact on a plane.
	EXPECT_NEAR(ramp.getSampleNormal(0, 0).x, -inv, 1e-5f);
}

TEST(HeightField, FromNormalizedMapsTheFullRange) {
	auto field = HeightField::fromNormalized({0, 65535, 32768, 0}, 2, 2, 1.0f, 100.0f, -10.0f);
	EXPECT_FLOAT_EQ(field->getSample(0, 0), -10.0f);
	EXPECT_FLOAT_EQ(field->getSample(1, 0), 90.0f);
	EXPECT_NEAR(field->getSample(0, 1), 40.0f, 0.01f);
	EXPECT_FLOAT_EQ(field->getMinHeight(), -10.0f);
	EXPECT_FLOAT_EQ(field->getMaxHeight(), 90.0f);
}

TEST(HeightField, LoadHeightmapFailsClearlyWithoutABake) {
	EXPECT_THROW(HeightField::loadHeightmap("assets/does/not/exist.height.png", 1.0f, 10.0f),
				 std::runtime_error);
}

// ---------------------------------------------------------------- noise

TEST(TerrainNoise, IsDeterministicPerSeedAndBounded) {
	TerrainNoiseSettings settings;
	settings.amplitude = 25.0f;
	const TerrainNoise a(settings), b(settings);
	settings.seed = 7;
	const TerrainNoise other(settings);
	bool anyDifferent = false;
	for (int i = 0; i < 400; i++) {
		const float x = i * 3.7f, z = i * -2.3f;
		EXPECT_EQ(a.sample(x, z), b.sample(x, z));
		EXPECT_LE(std::abs(a.sample(x, z)), 25.0f * 1.01f);
		anyDifferent |= a.sample(x, z) != other.sample(x, z);
	}
	EXPECT_TRUE(anyDifferent);

	auto field = HeightField::generate(17, 17, 2.0f, TerrainNoiseSettings{});
	EXPECT_LT(field->getMinHeight(), field->getMaxHeight());  // not flat
}

TEST(TerrainNoise, RejectsInvalidSettings) {
	TerrainNoiseSettings settings;
	settings.octaves = 0;
	EXPECT_THROW(TerrainNoise{settings}, std::invalid_argument);
	settings = {};
	settings.gain = 1.0f;
	EXPECT_THROW(TerrainNoise{settings}, std::invalid_argument);
	settings = {};
	settings.lacunarity = 1.0f;
	EXPECT_THROW(TerrainNoise{settings}, std::invalid_argument);
	settings = {};
	settings.frequency = 0.0f;
	EXPECT_THROW(TerrainNoise{settings}, std::invalid_argument);
}

// ---------------------------------------------------------------- mesher

TEST(TerrainMesher, ChunkGeometryMatchesTheFieldAndTerrainUv) {
	const HeightField field = planeField(17, 9, 0.5f, 0.0f, 1.0f);	// 2 x 1 chunks of 8
	const TerrainChunkGeometry g = TerrainMesher::buildChunkGeometry(field, 1, 0, 8);
	ASSERT_EQ(g.positions.size(), 9u * 9u * 3u);
	ASSERT_EQ(g.uvs.size(), 9u * 9u * 2u);
	// Vertex (x=2, z=3) of chunk 1 is sample (10, 3).
	const size_t v = 3 * 9 + 2;
	EXPECT_FLOAT_EQ(g.positions[v * 3 + 0], 1.0f);	// local to the chunk
	EXPECT_FLOAT_EQ(g.positions[v * 3 + 1], field.getSample(10, 3));
	EXPECT_FLOAT_EQ(g.positions[v * 3 + 2], 1.5f);
	EXPECT_FLOAT_EQ(g.uvs[v * 2 + 0], 10.0f / 16.0f);  // uv spans the whole terrain
	EXPECT_FLOAT_EQ(g.uvs[v * 2 + 1], 3.0f / 8.0f);
	EXPECT_THROW(TerrainMesher::buildChunkGeometry(field, 2, 0, 8), std::invalid_argument);
}

TEST(TerrainMesher, EveryLevelAndStitchCoversTheChunkFacingUp) {
	constexpr uint32_t quads = 16;
	for (uint32_t lod = 0; lod < 4; lod++) {
		for (uint8_t mask = 0; mask <= TERRAIN_EDGE_ALL; mask++) {
			const auto indices = TerrainMesher::buildChunkIndices(quads, lod, mask);
			ASSERT_EQ(indices.size() % 3, 0u);
			float area = 0.0f;
			for (size_t t = 0; t < indices.size(); t += 3) {
				for (int k = 0; k < 3; k++) ASSERT_LT(indices[t + k], (quads + 1) * (quads + 1));
				const float a = signedAreaFromAbove(indices[t], indices[t + 1], indices[t + 2],
													quads + 1);
				ASSERT_GT(a, 0.0f) << "lod " << lod << " mask " << int(mask)
								   << ": a triangle faces down or is degenerate";
				area += a;
			}
			// No gaps and no overlaps: the triangles tile the square exactly.
			EXPECT_FLOAT_EQ(area, float(quads * quads)) << "lod " << lod << " mask " << int(mask);
		}
	}
}

TEST(TerrainMesher, StitchedEdgesUseOnlyTheCoarserNeighborsVertices) {
	constexpr uint32_t quads = 16, side = quads + 1;
	for (uint32_t lod = 0; lod < 3; lod++) {
		const uint32_t coarseStep = 2u << lod;
		const auto indices = TerrainMesher::buildChunkIndices(quads, lod, TERRAIN_EDGE_ALL);
		for (uint32_t index : indices) {
			const uint32_t x = index % side, z = index / side;
			const bool onEdge = x == 0 || z == 0 || x == quads || z == quads;
			if (!onEdge) continue;
			const uint32_t along = (z == 0 || z == quads) ? x : z;
			EXPECT_EQ(along % coarseStep, 0u)
				<< "lod " << lod << " uses edge vertex (" << x << ", " << z
				<< ") that the coarser neighbor lacks (a T-junction crack)";
		}
		// The unstitched coarser neighbor draws exactly those edge vertices.
		const auto neighbor = TerrainMesher::buildChunkIndices(quads, lod + 1, 0);
		std::set<uint32_t> neighborNorthEdge, stitchedNorthEdge;
		for (uint32_t index : neighbor) {
			if (index / side == 0) neighborNorthEdge.insert(index % side);
		}
		for (uint32_t index : indices) {
			if (index / side == 0) stitchedNorthEdge.insert(index % side);
		}
		EXPECT_EQ(stitchedNorthEdge, neighborNorthEdge);
	}
}

TEST(TerrainMesher, ValidatesLayouts) {
	EXPECT_TRUE(TerrainMesher::isValidChunkLayout(32, 4));
	EXPECT_TRUE(TerrainMesher::isValidChunkLayout(32, 5));
	EXPECT_FALSE(TerrainMesher::isValidChunkLayout(32, 6));	 // no room to stitch the coarsest
	EXPECT_FALSE(TerrainMesher::isValidChunkLayout(24, 2));	 // not a power of two
	EXPECT_THROW(TerrainMesher::buildChunkIndices(8, 3, TERRAIN_EDGE_NORTH), std::invalid_argument);
	EXPECT_NO_THROW(TerrainMesher::buildChunkIndices(8, 3, 0));
}

// ---------------------------------------------------------------- level of detail

TEST(TerrainLod, NeighborsDifferByAtMostOneAndMasksMarkCoarserNeighbors) {
	TerrainLodLayout layout;
	layout.chunksX = 12;
	layout.chunksZ = 9;
	layout.chunkSize = 32.0f;
	layout.lodLevels = 5;
	layout.lodDistance = 40.0f;
	std::mt19937 rng(3);
	std::uniform_real_distribution<float> coord(-100.0f, 500.0f);
	for (int trial = 0; trial < 50; trial++) {
		const Vector3 viewer(coord(rng), coord(rng) * 0.2f, coord(rng));
		const TerrainLodSelection s = TerrainLod::select(layout, viewer, 0.0f, 20.0f);
		const auto at = [&](int x, int z) { return int(s.lods[z * layout.chunksX + x]); };
		for (int z = 0; z < int(layout.chunksZ); z++) {
			for (int x = 0; x < int(layout.chunksX); x++) {
				ASSERT_LT(at(x, z), int(layout.lodLevels));
				const uint8_t mask = s.stitchMasks[z * layout.chunksX + x];
				const std::pair<int, int> dirs[4] = {{0, -1}, {0, 1}, {-1, 0}, {1, 0}};
				const uint8_t bits[4] = {TERRAIN_EDGE_NORTH, TERRAIN_EDGE_SOUTH,
										 TERRAIN_EDGE_WEST, TERRAIN_EDGE_EAST};
				for (int d = 0; d < 4; d++) {
					const int nx = x + dirs[d].first, nz = z + dirs[d].second;
					if (nx < 0 || nz < 0 || nx >= int(layout.chunksX) || nz >= int(layout.chunksZ)) {
						EXPECT_FALSE(mask & bits[d]);
						continue;
					}
					ASSERT_LE(std::abs(at(x, z) - at(nx, nz)), 1);
					EXPECT_EQ(bool(mask & bits[d]), at(nx, nz) > at(x, z));
				}
			}
		}
	}
}

TEST(TerrainLod, DetailFallsOffWithDistance) {
	TerrainLodLayout layout;
	layout.chunksX = 16;
	layout.chunksZ = 1;
	layout.chunkSize = 50.0f;
	layout.lodLevels = 4;
	layout.lodDistance = 60.0f;
	const TerrainLodSelection s = TerrainLod::select(layout, {25.0f, 5.0f, 25.0f}, 0.0f, 10.0f);
	EXPECT_EQ(s.lods.front(), 0);  // the viewer's chunk
	EXPECT_EQ(s.lods.back(), 3);   // ~725 m away: coarsest
	for (size_t i = 1; i < s.lods.size(); i++) EXPECT_GE(s.lods[i], s.lods[i - 1]);
	EXPECT_EQ(TerrainLod::levelForDistance(layout, 59.0f), 0);
	EXPECT_EQ(TerrainLod::levelForDistance(layout, 60.0f), 1);
	EXPECT_EQ(TerrainLod::levelForDistance(layout, 130.0f), 2);
}

// ---------------------------------------------------------------- splat map

TEST(TerrainSplatMap, WeightsStayNormalizedWhilePainting) {
	TerrainSplatMap map(32, 32);
	EXPECT_EQ(map.getWeights(5, 5), Vector4(1, 0, 0, 0));
	const uint64_t before = map.getRevision();
	map.paint({0.5f, 0.5f}, 0.2f, 2, 1.0f);
	map.paint({0.6f, 0.5f}, 0.3f, 3, 0.5f);
	EXPECT_GT(map.getRevision(), before);
	for (size_t i = 0; i < map.getPixels().size(); i += 4) {
		const auto* p = &map.getPixels()[i];
		ASSERT_EQ(p[0] + p[1] + p[2] + p[3], 255);
	}
	EXPECT_GT(map.getWeights(16, 16).z, 0.5f);	// brush center: mostly layer 2
	EXPECT_EQ(map.getWeights(0, 31), Vector4(1, 0, 0, 0));	// outside both brushes
	EXPECT_THROW(map.paint({0.5f, 0.5f}, 0.1f, 4, 1.0f), std::out_of_range);
	EXPECT_THROW(map.paint({0.5f, 0.5f}, 0.0f, 1, 1.0f), std::invalid_argument);
	EXPECT_THROW(TerrainSplatMap(0, 4), std::invalid_argument);
}

TEST(TerrainSplatMap, RulesChooseLayersByHeightAndSlope) {
	// Flat lowland (x < 10), then a steep ramp (x >= 10) climbing high.
	HeightField field(41, 41, 1.0f);
	for (uint32_t z = 0; z < 41; z++) {
		for (uint32_t x = 0; x < 41; x++) {
			field.setSample(x, z, x < 10 ? 0.0f : (x - 10) * 3.0f);
		}
	}
	TerrainSplatRule grass;	// low, gentle ground
	grass.maxHeight = 1.0f;
	grass.maxSlope = 20.0f;
	TerrainSplatRule rock;	// steep ground
	rock.minSlope = 45.0f;
	rock.blend = 1.0f;
	TerrainSplatMap map(40, 40);
	EXPECT_EQ(map.getRule(1).strength, 0.0f);	 // layers 1..3 start disabled
	map.setRule(0, grass);
	map.setRule(2, rock);
	map.generateFromRules(field);
	EXPECT_GT(map.getWeights(2, 20).x, 0.9f);	// flat lowland -> grass
	EXPECT_GT(map.getWeights(30, 20).z, 0.9f);	// 71 degree ramp -> rock
	EXPECT_EQ(map.getWeights(30, 20).y, 0.0f);
}

// ---------------------------------------------------------------- materials

TEST(ShaderMaterial, StoresParametersAndBoundsChecksSlots) {
	ShaderMaterial material("assets/shaders/my_surface.frag");
	EXPECT_EQ(material.getFragmentShaderPath(), "assets/shaders/my_surface.frag");
	material.setParameter(0, {1, 2, 3, 4}).setParameter(15, {5, 6, 7, 8});
	EXPECT_EQ(material.getParameter(15), Vector4(5, 6, 7, 8));
	EXPECT_EQ(material.getParameterBlock().params[0], Vector4(1, 2, 3, 4));
	EXPECT_THROW(material.setParameter(16, Vector4(0.0f)), std::out_of_range);
	EXPECT_THROW(material.getCustomTexture(5), std::out_of_range);
	EXPECT_EQ(material.getCustomTexture(2), nullptr);
	EXPECT_THROW(ShaderMaterial(""), std::invalid_argument);
	EXPECT_EQ(material.getVertexShaderPath(), "assets/shaders/mesh.vert");
	EXPECT_TRUE(material.isNearClipped());
	EXPECT_FALSE(material.setNearClipped(false).isNearClipped());
	material.setVertexShader("assets/shaders/my_waves.vert");
	EXPECT_EQ(material.getVertexShaderPath(), "assets/shaders/my_waves.vert");
	EXPECT_THROW(material.setVertexShader(""), std::invalid_argument);

	// The standard Material never replaces the pass program.
	Material plain;
	EXPECT_EQ(plain.getSurfaceProgram(false), nullptr);
}

TEST(TerrainMaterial, LayersMapToShaderParameters) {
	TerrainMaterial material(64);
	EXPECT_EQ(material.getFragmentShaderPath(), TerrainMaterial::kShaderPath);
	TerrainLayer rock;
	rock.tint = {0.5f, 0.4f, 0.3f};
	rock.tiling = 8.0f;
	rock.roughness = 0.7f;
	rock.metallic = 0.1f;
	material.setLayer(2, rock);
	EXPECT_EQ(material.getParameter(2), Vector4(8.0f, 0.7f, 0.1f, 0.0f));  // no texture
	EXPECT_EQ(material.getParameter(6), Vector4(0.5f, 0.4f, 0.3f, 0.0f));
	EXPECT_EQ(material.getSplatMap().getWidth(), 64u);
	EXPECT_THROW(material.setLayer(4, rock), std::out_of_range);
	EXPECT_EQ(material.getParameter(TerrainMaterial::kShadingParameter),
			  Vector4(6.0f, 40.0f, 18.0f, 1.0f));
	material.setHeightBlend(0.0f).setTriplanarSlope(30.0f).setTriplanarWidth(10.0f).setMacroStrength(
		0.5f);
	EXPECT_EQ(material.getParameter(TerrainMaterial::kShadingParameter),
			  Vector4(0.0f, 30.0f, 10.0f, 0.5f));
	EXPECT_THROW(material.setMacroStrength(std::numeric_limits<float>::quiet_NaN()),
				 std::invalid_argument);
}

// ---------------------------------------------------------------- physics and navigation

namespace {

/** A headless physics setup: server first, so the scene dies before it. */
class TerrainPhysicsTest : public ::testing::Test {
   protected:
	PhysicsServer server{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	_own<Scene> root = _own_mk<Scene>();
};

}  // namespace

TEST_F(TerrainPhysicsTest, HeightFieldColliderMatchesTheSurface) {
	const HeightField field = planeField(17, 17, 0.5f, 0.25f, 0.5f);
	const std::vector<float>& samples = field.getSamples();
	RigidBodySettings ground;
	ground.motionType = MotionType::Static;
	auto object = _own_mk<WorldObject>();
	object->setWorldPosition({10.0f, -2.0f, 20.0f});
	object->addComponent(
		_own_mk<RigidBodyComponent>(CollisionShape::heightField(samples, 17, 0.5f), ground));
	root->addChild(std::move(object));

	const float x = 3.3f, z = 5.1f;
	auto hit = root->getPhysicsWorld()->raycast({10.0f + x, 50.0f, 20.0f + z}, {0, -1, 0}, 100.0f);
	ASSERT_TRUE(hit.has_value());
	EXPECT_NEAR(hit->point.y, -2.0f + field.getHeightAt(x, z), 0.02f);

	EXPECT_THROW(CollisionShape::heightField(samples, 16, 0.5f), std::invalid_argument);
	EXPECT_THROW(CollisionShape::heightField(samples, 17, 0.0f), std::invalid_argument);
	RigidBodySettings dynamic;
	dynamic.motionType = MotionType::Dynamic;
	EXPECT_THROW(RigidBodyComponent(CollisionShape::heightField(samples, 17, 0.5f), dynamic),
				 std::invalid_argument);
}

TEST(TerrainComponent, ValidatesTheHeightFieldLayout) {
	auto material = TerrainMaterial::create(16);
	auto field = std::make_shared<HeightField>(65, 33, 1.0f);  // 2 x 1 chunks of 32
	EXPECT_NO_THROW(TerrainComponent(field, material));
	TerrainComponent terrain(field, material);
	EXPECT_EQ(terrain.getChunkCountX(), 2u);
	EXPECT_EQ(terrain.getChunkCountZ(), 1u);
	EXPECT_FLOAT_EQ(terrain.getChunkSize(), 32.0f);

	auto odd = std::make_shared<HeightField>(64, 33, 1.0f);
	EXPECT_THROW(TerrainComponent(odd, material), std::invalid_argument);
	TerrainSettings tooManyLevels;
	tooManyLevels.lodLevels = 6;
	EXPECT_THROW(TerrainComponent(field, material, tooManyLevels), std::invalid_argument);
	EXPECT_THROW(TerrainComponent(nullptr, material), std::invalid_argument);
}

TEST(TerrainComponent, BakedNavMeshRoutesAcrossTheTerrain) {
	TerrainNoiseSettings hills;
	hills.amplitude = 3.0f;
	hills.frequency = 0.02f;
	auto field = HeightField::generate(65, 65, 1.0f, hills);
	TerrainComponent terrain(field, TerrainMaterial::create(16));
	EXPECT_THROW(terrain.buildNavMesh({}, 4), std::invalid_argument);

	NavServer server;
	_own<Scene> root = _own_mk<Scene>();
	root->getNavWorld()->setNavMesh(terrain.buildNavMesh({}, 1));
	const Vector3 start(5.0f, field->getHeightAt(5.0f, 5.0f), 5.0f);
	const Vector3 end(58.0f, field->getHeightAt(58.0f, 60.0f), 60.0f);
	const NavPath path = root->getNavWorld()->findPath(start, end, {2.0f, 6.0f, 2.0f});
	ASSERT_TRUE(path.isValid());
	EXPECT_FALSE(path.isPartial());
	EXPECT_GE(path.getLength(), glm::length(Vector2(53.0f, 55.0f)) - 1.0f);
	// Path points lie on the ground.
	for (size_t i = 0; i < path.getPointCount(); i++) {
		const Vector3 p = path.getPoint(i);
		EXPECT_NEAR(p.y, field->getHeightAt(p.x, p.z), 1.0f);
	}
}

TEST(TerrainComponent, RejectsAColliderThatJoltCannotBuild) {
	auto material = TerrainMaterial::create(8);
	auto field = std::make_shared<HeightField>(3, 3, 1.0f);
	TerrainSettings collision;
	collision.chunkQuads = 2;
	collision.lodLevels = 1;
	collision.collision = true;
	EXPECT_THROW(TerrainComponent(field, material, collision), std::invalid_argument);
	collision.collision = false;
	EXPECT_NO_THROW(TerrainComponent(field, material, collision));
}

TEST(TerrainComponent, DirtyHaloCoversBothSidesOfAChunkBoundary) {
	auto field = std::make_shared<HeightField>(17, 17, 1.0f);
	TerrainSettings settings;
	settings.chunkQuads = 8;
	settings.lodLevels = 3;
	settings.collision = false;
	TerrainComponent terrain(field, TerrainMaterial::create(8), settings);
	const std::vector<uint32_t> edge = terrain.chunksAffectedBy(8, 8, 8, 8);
	EXPECT_EQ(std::set<uint32_t>(edge.begin(), edge.end()),
			  (std::set<uint32_t>{0, 1, terrain.getChunkCountX(), terrain.getChunkCountX() + 1}));

	field->setSample(8, 8, 42.0f);
	const TerrainChunkGeometry northWest =
		TerrainMesher::buildChunkGeometry(*field, 0, 0, settings.chunkQuads);
	const TerrainChunkGeometry southEast =
		TerrainMesher::buildChunkGeometry(*field, 1, 1, settings.chunkQuads);
	const uint32_t side = settings.chunkQuads + 1;
	const size_t corner = (static_cast<size_t>(8) * side + 8) * 3 + 1;
	EXPECT_FLOAT_EQ(northWest.positions[corner], 42.0f);
	EXPECT_FLOAT_EQ(southEast.positions[1], 42.0f);
	EXPECT_FLOAT_EQ(southEast.normals[1], 1.0f);
}

TEST(TerrainComponent, WorldBrushIsCircularInMeters) {
	auto field = std::make_shared<HeightField>(33, 17, 2.0f);	// 64 m by 32 m
	TerrainSettings settings;
	settings.chunkQuads = 16;
	settings.lodLevels = 4;
	settings.collision = false;
	TerrainComponent terrain(field, TerrainMaterial::create(64), settings);
	terrain.paintLayer(Vector3(32.0f, 0.0f, 16.0f), 8.0f, 1, 1.0f);
	const TerrainSplatMap& splat = terrain.getMaterial().getSplatMap();
	int minX = 64, maxX = -1, minY = 64, maxY = -1;
	for (uint32_t y = 0; y < splat.getHeight(); y++) {
		for (uint32_t x = 0; x < splat.getWidth(); x++) {
			if (splat.getWeights(x, y).y <= 0.0f) continue;
			minX = std::min(minX, static_cast<int>(x));
			maxX = std::max(maxX, static_cast<int>(x));
			minY = std::min(minY, static_cast<int>(y));
			maxY = std::max(maxY, static_cast<int>(y));
		}
	}
	ASSERT_LT(minX, maxX);
	const float metersPerTexelX = field->getSizeX() / splat.getWidth();
	const float metersPerTexelZ = field->getSizeZ() / splat.getHeight();
	const float spanX = (maxX - minX) * metersPerTexelX;
	const float spanZ = (maxY - minY) * metersPerTexelZ;
	EXPECT_NEAR(spanX, 16.0f, 1.5f);
	EXPECT_NEAR(spanZ, 16.0f, 1.5f);
}

TEST(HeightField, RaycastHitsTheFullResolutionSurface) {
	const HeightField field = planeField(9, 9, 1.0f, 1.0f, 0.0f);
	const auto down = field.raycast(Vector3(3.5f, 20.0f, 4.0f), Vector3(0.0f, -1.0f, 0.0f), 100.0f);
	ASSERT_TRUE(down.has_value());
	EXPECT_NEAR(down->position.y, 3.5f, 1e-4f);
	EXPECT_NEAR(down->distance, 16.5f, 1e-3f);

	const auto up = field.raycast(Vector3(3.5f, -5.0f, 4.0f), Vector3(0.0f, 1.0f, 0.0f), 100.0f);
	ASSERT_TRUE(up.has_value());
	EXPECT_NEAR(up->position.y, 3.5f, 1e-4f);
	EXPECT_NEAR(up->distance, 8.5f, 1e-3f);

	EXPECT_FALSE(field.raycast(Vector3(0.0f, 20.0f, 4.0f), Vector3(1.0f, 0.0f, 0.0f), 100.0f));
	EXPECT_FALSE(field.raycast(Vector3(3.5f, 20.0f, 4.0f), Vector3(0.0f, -1.0f, 0.0f), 16.0f));

	const auto diagonal =
		field.raycast(Vector3(-2.0f, 10.0f, 4.0f), Vector3(1.0f, -1.0f, 0.0f), 100.0f);
	ASSERT_TRUE(diagonal.has_value());
	EXPECT_NEAR(diagonal->position.x, 4.0f, 1e-3f);
	EXPECT_NEAR(diagonal->position.y, 4.0f, 1e-3f);
	EXPECT_NEAR(diagonal->position.z, 4.0f, 1e-3f);
	EXPECT_NEAR(diagonal->distance, 6.0f * std::sqrt(2.0f), 1e-3f);
	EXPECT_NEAR(diagonal->normal.x, -0.70710678f, 1e-3f);
	EXPECT_NEAR(diagonal->normal.y, 0.70710678f, 1e-3f);
	EXPECT_NEAR(diagonal->normal.z, 0.0f, 1e-3f);

	auto heights = std::make_shared<HeightField>(field);
	TerrainComponent terrain(heights, TerrainMaterial::create(8), [] {
		TerrainSettings settings;
		settings.chunkQuads = 8;
		settings.lodLevels = 3;
		settings.collision = false;
		return settings;
	}());
	const auto wrapped = terrain.raycast(Vector3(3.5f, 20.0f, 4.0f), Vector3(0.0f, -1.0f, 0.0f), 100.0f);
	ASSERT_TRUE(wrapped.has_value());
	EXPECT_NEAR(wrapped->position.y, 3.5f, 1e-4f);
	EXPECT_THROW(field.raycast(Vector3(0.0f), Vector3(0.0f), 1.0f), std::invalid_argument);
}

TEST(TerrainFormat, RoundTripsQuantizedHeightsAndSplat) {
	format::TerrainFileData data;
	data.width = 2;
	data.depth = 2;
	data.spacing = 2.0f;
	data.minHeight = -4.0f;
	data.maxHeight = 6.0f;
	data.heights = {0, 32768, 65535, 0};
	data.splatWidth = 2;
	data.splatHeight = 1;
	data.splat = {255, 0, 0, 0, 0, 255, 0, 0};
	data.chunkQuads = 4;
	data.lodLevels = 2;
	data.lodDistance = 12.5f;
	data.collision = 0;
	data.castShadows = 1;
	data.heightBlend = 3.0f;
	data.triplanarSlope = 35.0f;
	data.triplanarWidth = 12.0f;
	data.macroStrength = 0.25f;
	data.layers[1].tint[0] = 0.2f;
	data.layers[1].tiling = 8.0f;
	data.layers[1].albedoPath = "assets/textures/rock.png";

	const std::vector<uint8_t> bytes = format::writeTerrain(data);
	const format::TerrainFileData read = format::readTerrain(bytes.data(), bytes.size(), "t");
	EXPECT_EQ(read.heights, data.heights);
	EXPECT_EQ(read.splat, data.splat);
	EXPECT_FLOAT_EQ(read.lodDistance, 12.5f);
	EXPECT_EQ(read.layers[1].albedoPath, data.layers[1].albedoPath);
	EXPECT_EQ(read.collision, 0);

	format::TerrainFileData flat = data;
	flat.minHeight = 3.0f;
	flat.maxHeight = 3.0f;
	flat.heights = {0, 0, 0, 0};
	const auto field = HeightField::fromNormalized(flat.heights, flat.width, flat.depth, flat.spacing,
												   0.0f, flat.minHeight);
	EXPECT_FLOAT_EQ(field->getSample(0, 0), 3.0f);
	EXPECT_FLOAT_EQ(field->getSample(1, 1), 3.0f);

	std::vector<uint8_t> trailing = bytes;
	trailing.push_back(1);
	EXPECT_THROW(format::readTerrain(trailing.data(), trailing.size(), "t"), std::runtime_error);
	std::vector<uint8_t> bad = bytes;
	bad[0] = 'X';
	EXPECT_THROW(format::readTerrain(bad.data(), bad.size(), "t"), std::runtime_error);
}
