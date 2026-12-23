#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <vector>

#include "navigation/NavAgent.h"
#include "navigation/NavMesh.h"
#include "navigation/NavServer.h"
#include "navigation/NavTypes.h"
#include "navigation/NavWorld.h"
#include "renders/DebugDraw.h"
#include "renders/generic/Buffer.h"
#include "renders/generic/Material.h"
#include "renders/generic/Mesh.h"
#include "scene/components/MeshComponent.h"
#include "scene/Scene.h"
#include "scene/WorldObject.h"

using namespace bird;

namespace {

constexpr float kStep = 1.0f / 60.0f;

/** Appends an axis-aligned box (12 triangles, outward CCW winding) to a triangle soup. */
void appendBox(std::vector<Vector3>& verts, std::vector<uint32_t>& indices,
			   const Vector3& minPt, const Vector3& maxPt) {
	const uint32_t b = static_cast<uint32_t>(verts.size());
	verts.push_back({minPt.x, minPt.y, minPt.z});  // 0
	verts.push_back({maxPt.x, minPt.y, minPt.z});  // 1
	verts.push_back({maxPt.x, maxPt.y, minPt.z});  // 2
	verts.push_back({minPt.x, maxPt.y, minPt.z});  // 3
	verts.push_back({minPt.x, minPt.y, maxPt.z});  // 4
	verts.push_back({maxPt.x, minPt.y, maxPt.z});  // 5
	verts.push_back({maxPt.x, maxPt.y, maxPt.z});  // 6
	verts.push_back({minPt.x, maxPt.y, maxPt.z});  // 7

	const uint32_t boxTris[] = {
		// Top (+Y)
		3, 7, 6, 3, 6, 2,
		// Bottom (-Y)
		0, 1, 5, 0, 5, 4,
		// Front (+Z)
		4, 5, 6, 4, 6, 7,
		// Back (-Z)
		1, 0, 3, 1, 3, 2,
		// Right (+X)
		5, 1, 2, 5, 2, 6,
		// Left (-X)
		0, 4, 7, 0, 7, 3,
	};
	for (uint32_t idx : boxTris) {
		indices.push_back(b + idx);
	}
}

/** Builds a simple 40x40 m flat floor slab with top face at y = 0. */
_ref<NavMesh> buildFlatFloorNavMesh(const NavMeshBuildSettings& settings = {}) {
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendBox(verts, indices, {-20.0f, -1.0f, -20.0f}, {20.0f, 0.0f, 20.0f});
	return NavMesh::build(verts, indices, settings);
}

/**
 * Builds a 40x40 m floor with a tall central wall at x in [-1, 1], z in [-12, 12],
 * forcing agents travelling from (-10, 0, 0) to (10, 0, 0) to route around z = +/-12.
 */
_ref<NavMesh> buildWalledFloorNavMesh(const NavMeshBuildSettings& settings = {}) {
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendBox(verts, indices, {-20.0f, -1.0f, -20.0f}, {20.0f, 0.0f, 20.0f});
	appendBox(verts, indices, {-1.0f, 0.0f, -12.0f}, {1.0f, 4.0f, 12.0f});
	return NavMesh::build(verts, indices, settings);
}

/** Headless navigation fixture: NavServer first so Scene/NavWorld die before it. */
class NavigationTest : public ::testing::Test {
   protected:
	NavServer server;
	_own<Scene> root = _own_mk<Scene>();

	struct AgentEntity {
		WorldObject* object;
		NavAgent* agent;
	};

	AgentEntity addAgent(Scene& scene, const Vector3& position,
						 const NavAgentSettings& settings = {}) {
		auto obj = _own_mk<WorldObject>();
		auto comp = _own_mk<NavAgent>(settings);
		NavAgent* rawAgent = comp.get();
		obj->setWorldPosition(position);
		obj->addComponent(std::move(comp));
		WorldObject* rawObj = obj.get();
		scene.addChild(std::move(obj));
		return {rawObj, rawAgent};
	}

	AgentEntity addAgent(const Vector3& position,
						 const NavAgentSettings& settings = {}) {
		return addAgent(*root, position, settings);
	}

	void stepFrames(int count, float dt = kStep) {
		for (int i = 0; i < count; ++i) {
			server.step(dt);
		}
	}
};

}  // namespace

// ------------------------------------------------------------- Recast baking

TEST(NavMeshBuildTest, BakesFlatFloorAndValidatesGeometry) {
	auto navMesh = buildFlatFloorNavMesh();
	ASSERT_NE(navMesh, nullptr);
	EXPECT_TRUE(navMesh->isValid());
	EXPECT_GE(navMesh->getTileCount(), 1);
	EXPECT_GE(navMesh->getPolyCount(), 1);
}

TEST(NavMeshBuildTest, RejectsInvalidInputsAndSettings) {
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	EXPECT_THROW(NavMesh::build(verts, indices), std::invalid_argument);

	appendBox(verts, indices, {-5, -1, -5}, {5, 0, 5});

	NavMeshBuildSettings badCell;
	badCell.cellSize = 0.0f;
	EXPECT_THROW(NavMesh::build(verts, indices, badCell), std::invalid_argument);

	NavMeshBuildSettings badSlope;
	badSlope.agentMaxSlope = 95.0f;
	EXPECT_THROW(NavMesh::build(verts, indices, badSlope), std::invalid_argument);

	NavMeshBuildSettings badVerts;
	badVerts.vertsPerPoly = 7;
	EXPECT_THROW(NavMesh::build(verts, indices, badVerts), std::invalid_argument);

	// Bad index count
	indices.pop_back();
	EXPECT_THROW(NavMesh::build(verts, indices), std::invalid_argument);
}

TEST(NavMeshBuildTest, HonorsAgentMaxClimbOnStairs) {
	// Two platforms separated by a 0.4 m vertical step.
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendBox(verts, indices, {-10.0f, -1.0f, -5.0f}, {0.0f, 0.0f, 5.0f});
	appendBox(verts, indices, {0.0f, -1.0f, -5.0f}, {10.0f, 0.4f, 5.0f});

	// Climbable with agentMaxClimb = 0.6 m
	NavMeshBuildSettings climbable;
	climbable.cellSize = 0.2f;
	climbable.cellHeight = 0.1f;
	climbable.agentMaxClimb = 0.6f;
	auto meshClimb = NavMesh::build(verts, indices, climbable);
	NavPath okPath = meshClimb->findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.4f, 0.0f});
	EXPECT_TRUE(okPath.isValid());
	EXPECT_FALSE(okPath.isPartial());

	// Unclimbable with agentMaxClimb = 0.15 m
	NavMeshBuildSettings tooHigh = climbable;
	tooHigh.agentMaxClimb = 0.15f;
	auto meshBlocked = NavMesh::build(verts, indices, tooHigh);
	NavPath blockedPath =
		meshBlocked->findPath({-5.0f, 0.0f, 0.0f}, {5.0f, 0.4f, 0.0f});
	EXPECT_TRUE(!blockedPath.isValid() || blockedPath.isPartial());
}

// ------------------------------------------------------------- Serialization

TEST(NavMeshSerializationTest, RoundTripBinaryBufferAndFile) {
	NavMeshBuildSettings settings;
	settings.agentRadius = 0.5f;
	settings.agentHeight = 1.9f;
	settings.agentMaxClimb = 0.45f;
	settings.agentMaxSlope = 40.0f;

	auto original = buildWalledFloorNavMesh(settings);
	ASSERT_TRUE(original->isValid());

	// In-memory serialize / deserialize
	std::vector<uint8_t> bytes = original->serialize();
	ASSERT_GT(bytes.size(), 64u);

	auto restored = NavMesh::deserialize(bytes.data(), bytes.size());
	ASSERT_NE(restored, nullptr);
	EXPECT_TRUE(restored->isValid());
	EXPECT_EQ(restored->getTileCount(), original->getTileCount());
	EXPECT_EQ(restored->getPolyCount(), original->getPolyCount());
	EXPECT_FLOAT_EQ(restored->getBuildSettings().agentRadius, 0.5f);
	EXPECT_FLOAT_EQ(restored->getBuildSettings().agentHeight, 1.9f);
	EXPECT_FLOAT_EQ(restored->getBuildSettings().agentMaxClimb, 0.45f);
	EXPECT_FLOAT_EQ(restored->getBuildSettings().agentMaxSlope, 40.0f);

	// File saveToFile / loadFromFile
	const auto tmpPath =
		std::filesystem::temp_directory_path() / "bird_navmesh_roundtrip_test.bnav";
	ASSERT_TRUE(original->saveToFile(tmpPath.string()));
	auto fromFile = NavMesh::loadFromFile(tmpPath.string());
	std::filesystem::remove(tmpPath);

	ASSERT_NE(fromFile, nullptr);
	EXPECT_TRUE(fromFile->isValid());
	EXPECT_EQ(fromFile->getPolyCount(), original->getPolyCount());

	// Identical pathfinding query results
	NavPath p1 = original->findPath({-10.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
	NavPath p2 = fromFile->findPath({-10.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
	ASSERT_TRUE(p1.isValid());
	ASSERT_TRUE(p2.isValid());
	EXPECT_EQ(p1.getPointCount(), p2.getPointCount());
	EXPECT_NEAR(p1.getLength(), p2.getLength(), 1e-3f);

	// Corrupt / truncated buffers return nullptr safely
	EXPECT_EQ(NavMesh::deserialize(nullptr, 0), nullptr);
	EXPECT_EQ(NavMesh::deserialize(bytes.data(), 12), nullptr);
	bytes[0] ^= 0xFF;  // corrupt magic
	EXPECT_EQ(NavMesh::deserialize(bytes.data(), bytes.size()), nullptr);
}

// ------------------------------------------------------------- Detour queries

TEST(NavMeshQueryTest, FindNearestPointAndFindPathAroundWall) {
	auto navMesh = buildWalledFloorNavMesh();

	// Nearest point snaps a point hovering above the floor onto y = 0.
	auto snapped = navMesh->findNearestPoint({-8.0f, 2.0f, 3.0f});
	ASSERT_TRUE(snapped.has_value());
	EXPECT_NEAR(snapped->position.x, -8.0f, 0.3f);
	EXPECT_NEAR(snapped->position.y, 0.0f, 0.25f);
	EXPECT_NEAR(snapped->position.z, 3.0f, 0.3f);
	EXPECT_NE(snapped->polyRef, 0u);

	// Far outside the floor returns nullopt.
	EXPECT_FALSE(navMesh->findNearestPoint({200.0f, 0.0f, 200.0f}).has_value());

	// Path around the central wall (z in [-12, 12]) must detour past |z| > 11.
	NavPath path = navMesh->findPath({-10.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
	ASSERT_TRUE(path.isValid());
	EXPECT_FALSE(path.isPartial());
	EXPECT_GT(path.getPointCount(), 2u);
	EXPECT_GT(path.getLength(), 26.0f);  // straight line would be 20 m

	float maxAbsZ = 0.0f;
	for (size_t i = 0; i < path.getPointCount(); ++i) {
		maxAbsZ = std::max(maxAbsZ, static_cast<float>(std::abs(path.getPoint(i).z)));
	}
	EXPECT_GT(maxAbsZ, 11.0f);
}

// ------------------------------------------------------------- NavAgent & Crowd

TEST_F(NavigationTest, AgentNavigatesAroundWallAndReachesDestination) {
	root->getNavWorld()->setNavMesh(buildWalledFloorNavMesh());

	NavAgentSettings settings;
	settings.maxSpeed = 5.0f;
	settings.maxAcceleration = 12.0f;
	settings.stoppingDistance = 0.5f;

	AgentEntity npc = addAgent({-10.0f, 0.0f, 0.0f}, settings);
	EXPECT_EQ(root->getNavWorld()->getAgentCount(), 1u);
	EXPECT_FALSE(npc.agent->hasDestination());
	EXPECT_FALSE(npc.agent->hasReachedDestination());

	const Vector3 goal(10.0f, 0.0f, 0.0f);
	ASSERT_TRUE(npc.agent->setDestination(goal));
	EXPECT_TRUE(npc.agent->hasDestination());
	EXPECT_FALSE(npc.agent->hasReachedDestination());

	// Simulate up to 12 seconds at 60 Hz (path is ~32 m at 5 m/s => ~6.5-8 s)
	for (int i = 0; i < 720 && !npc.agent->hasReachedDestination(); ++i) {
		server.step(kStep);
	}

	EXPECT_TRUE(npc.agent->hasReachedDestination());
	EXPECT_FALSE(npc.agent->hasDestination());
	const Vector3 finalPos = npc.object->getWorldPosition();
	const float distXZ = std::hypot(finalPos.x - goal.x, finalPos.z - goal.z);
	EXPECT_LE(distXZ, settings.stoppingDistance + 0.1f);
}

TEST_F(NavigationTest, StopHaltsAgentImmediately) {
	root->getNavWorld()->setNavMesh(buildFlatFloorNavMesh());

	NavAgentSettings settings;
	settings.maxSpeed = 4.0f;
	settings.maxAcceleration = 10.0f;
	AgentEntity npc = addAgent({-12.0f, 0.0f, 0.0f}, settings);

	ASSERT_TRUE(npc.agent->setDestination({12.0f, 0.0f, 0.0f}));
	stepFrames(60);  // 1 second of movement
	EXPECT_GT(npc.object->getWorldPosition().x, -11.0f);
	EXPECT_TRUE(npc.agent->isMoving());

	npc.agent->stop();
	EXPECT_FALSE(npc.agent->hasDestination());
	EXPECT_FALSE(npc.agent->hasReachedDestination());
	EXPECT_FALSE(npc.agent->isMoving());

	const Vector3 stoppedPos = npc.object->getWorldPosition();
	stepFrames(30);
	EXPECT_NEAR(glm::length(npc.object->getWorldPosition() - stoppedPos), 0.0f, 1e-3f);
}

TEST_F(NavigationTest, ExternalTeleportSyncsCrowdAgent) {
	root->getNavWorld()->setNavMesh(buildFlatFloorNavMesh());

	AgentEntity npc = addAgent({-10.0f, 0.0f, 0.0f});
	stepFrames(5);

	// Teleport the entity manually
	npc.object->setWorldPosition({8.0f, 0.0f, 5.0f});
	stepFrames(5);

	const Vector3 pos = npc.object->getWorldPosition();
	EXPECT_NEAR(pos.x, 8.0f, 0.3f);
	EXPECT_NEAR(pos.z, 5.0f, 0.3f);
}

TEST_F(NavigationTest, RotatingHostDoesNotResetAgentVelocity) {
	root->getNavWorld()->setNavMesh(buildFlatFloorNavMesh());

	NavAgentSettings settings;
	settings.maxSpeed = 3.0f;
	settings.updateRotation = false;
	AgentEntity npc = addAgent({-12.0f, 0.0f, 0.0f}, settings);
	ASSERT_TRUE(npc.agent->setDestination({12.0f, 0.0f, 0.0f}));

	// A script turning its host every frame changes only the rotation; that
	// must not count as a teleport (which re-registers the crowd agent).
	for (int i = 0; i < 60; ++i) {
		npc.object->setWorldRotation(
			glm::angleAxis(0.05f * static_cast<float>(i), Vector3(0.0f, 1.0f, 0.0f)));
		server.step(kStep);
	}
	EXPECT_GT(glm::length(npc.agent->getVelocity()), 0.8f * settings.maxSpeed);
}

TEST_F(NavigationTest, PendingDestinationAppliesOnceNavMeshIsAssigned) {
	AgentEntity npc = addAgent({-5.0f, 0.0f, 0.0f});
	ASSERT_TRUE(npc.agent->setDestination({5.0f, 0.0f, 0.0f}));
	stepFrames(10);  // No navmesh yet; should not crash or move
	EXPECT_NEAR(npc.object->getWorldPosition().x, -5.0f, 1e-3f);

	// Assign NavMesh now; queued destination should activate automatically
	root->getNavWorld()->setNavMesh(buildFlatFloorNavMesh());
	for (int i = 0; i < 360 && !npc.agent->hasReachedDestination(); ++i) {
		server.step(kStep);
	}
	EXPECT_TRUE(npc.agent->hasReachedDestination());
	EXPECT_NEAR(npc.object->getWorldPosition().x, 5.0f, 0.5f);
}

TEST_F(NavigationTest, IsolatedSubSceneNavWorld) {
	root->getNavWorld()->setNavMesh(buildFlatFloorNavMesh());

	auto sub = _own_mk<Scene>();
	Scene* rawSub = sub.get();
	root->addChild(std::move(sub));

	NavWorld* subWorld = rawSub->createNavWorld();
	EXPECT_NE(subWorld, root->getNavWorld());
	EXPECT_TRUE(rawSub->ownsNavWorld());
	EXPECT_EQ(server.getWorlds().size(), 2u);

	subWorld->setNavMesh(buildFlatFloorNavMesh());
	AgentEntity a1 = addAgent(*root, {-2.0f, 0.0f, 0.0f});
	AgentEntity a2 = addAgent(*rawSub, {2.0f, 0.0f, 0.0f});
	EXPECT_EQ(root->getNavWorld()->getAgentCount(), 1u);
	EXPECT_EQ(subWorld->getAgentCount(), 1u);
	EXPECT_EQ(a1.agent->getWorld(), root->getNavWorld());
	EXPECT_EQ(a2.agent->getWorld(), subWorld);
}

// ------------------------------------------------------------- Debug Draw

TEST_F(NavigationTest, DebugDrawCachesNavMeshAndDrawsAgentPaths) {
	auto navMesh = buildFlatFloorNavMesh();
	root->getNavWorld()->setNavMesh(navMesh);

	AgentEntity npc = addAgent({-8.0f, 0.0f, 0.0f});
	ASSERT_TRUE(npc.agent->setDestination({8.0f, 0.0f, 0.0f}));
	stepFrames(5);

	DebugDrawList debugDraw;
	NavDebugSettings dbgSettings;
	root->getNavWorld()->debugDraw(debugDraw, dbgSettings);

	// Cached layer for NavMesh + transient lines for agent bounds & path
	EXPECT_FALSE(debugDraw.empty());
	EXPECT_GT(debugDraw.lineCount(), 10u);
	ASSERT_EQ(debugDraw.cachedLayers().size(), 1u);
	const uint64_t cachedVersion = debugDraw.cachedLayers().begin()->second.version;
	EXPECT_NE(cachedVersion, 0u);
	EXPECT_GT(debugDraw.vertices().size(), 0u);

	// Next frame: cached layer stays intact with same version
	debugDraw.clear();
	root->getNavWorld()->debugDraw(debugDraw, dbgSettings);
	ASSERT_EQ(debugDraw.cachedLayers().size(), 1u);
	EXPECT_EQ(debugDraw.cachedLayers().begin()->second.version, cachedVersion);

	// Changing a color setting invalidates and updates the cached layer version
	debugDraw.clear();
	dbgSettings.navMeshColor = Vector4(1.0f, 0.0f, 0.0f, 1.0f);
	root->getNavWorld()->debugDraw(debugDraw, dbgSettings);
	EXPECT_NE(debugDraw.cachedLayers().begin()->second.version, cachedVersion);
}

// ------------------------------------------- large scenes (issue #32)

namespace {

/**
 * A size x size metre terrain grid with gentle rolling height, cellSize
 * metres per quad; returns the height function so tests can probe it.
 */
void appendTerrain(std::vector<Vector3>& verts, std::vector<uint32_t>& indices,
				   float size, float quad) {
	const int n = static_cast<int>(size / quad);
	const uint32_t base = static_cast<uint32_t>(verts.size());
	const float half = size * 0.5f;
	for (int z = 0; z <= n; ++z) {
		for (int x = 0; x <= n; ++x) {
			const float wx = -half + x * quad;
			const float wz = -half + z * quad;
			// Rolling bowls up to 1.5 m, slopes well under 45 degrees.
			const float h = 1.5f * std::sin(wx * 0.05f) * std::cos(wz * 0.04f);
			verts.push_back({wx, h, wz});
		}
	}
	for (int z = 0; z < n; ++z) {
		for (int x = 0; x < n; ++x) {
			const uint32_t i = base + static_cast<uint32_t>(z * (n + 1) + x);
			const uint32_t row = static_cast<uint32_t>(n + 1);
			indices.insert(indices.end(), {i, i + row, i + 1, i + 1, i + row, i + row + 1});
		}
	}
}

/** Uploads a triangle soup as a CPU-only mesh (no graphics context). */
_ref<Mesh> hostMesh(const std::vector<Vector3>& verts,
					const std::vector<uint32_t>& indices) {
	auto positions = std::make_unique<float[]>(verts.size() * 3);
	for (size_t i = 0; i < verts.size(); ++i) {
		positions[i * 3] = verts[i].x;
		positions[i * 3 + 1] = verts[i].y;
		positions[i * 3 + 2] = verts[i].z;
	}
	auto idx = std::make_unique<uint32_t[]>(indices.size());
	std::copy(indices.begin(), indices.end(), idx.get());
	MeshBuilder builder;
	builder.setVertexBuffer(BufferBuilder<float>(BUFFER_STAGED | BUFFER_ARRAY)
								.data(std::move(positions), verts.size() * 3)
								.build());
	builder.setIndexBuffer(
		BufferBuilder<uint32_t>(BUFFER_STAGED | BUFFER_ELEMENT_ARRAY)
			.data(std::move(idx), indices.size())
			.build());
	return builder.build();
}

/** Adds a static object with one mesh and an optional material. */
MeshComponent* addStatic(Scene& scene, _ref<Mesh> mesh,
						 NavContribution contribution = NavContribution::Auto,
						 _ref<Material> material = nullptr) {
	auto object = _own_mk<WorldObject>();
	auto component = _own_mk<MeshComponent>(std::move(mesh));
	MeshComponent* raw = component.get();
	component->setNavContribution(contribution);
	if (material) component->setMaterial(0, material);
	object->addComponent(std::move(component));
	scene.addChild(std::move(object));
	return raw;
}

/** Terrain plus a ring of box props, like a Far Reach arena. */
void appendArena(std::vector<Vector3>& verts, std::vector<uint32_t>& indices,
				 float size, int props) {
	appendTerrain(verts, indices, size, 2.0f);
	for (int i = 0; i < props; ++i) {
		const float angle = 6.2831853f * static_cast<float>(i) / props;
		const float radius = size * 0.3f;
		const Vector3 c(std::cos(angle) * radius, 0.0f, std::sin(angle) * radius);
		appendBox(verts, indices, c - Vector3(1.5f, 1.0f, 1.5f),
				  c + Vector3(1.5f, 4.0f, 1.5f));
	}
}

}  // namespace

TEST(NavMeshLargeSceneTest, Bakes280MetreArenaAsTilesAndPathsAcrossIt) {
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendArena(verts, indices, 280.0f, 40);
	const auto start = std::chrono::steady_clock::now();
	const _ref<NavMesh> nav = NavMesh::build(verts, indices);
	const double seconds = std::chrono::duration<double>(
							   std::chrono::steady_clock::now() - start)
							   .count();
	ASSERT_TRUE(nav->isValid());
	EXPECT_GT(nav->getTileCount(), 100);  // 280 m / 19.2 m tiles per axis
	EXPECT_LT(seconds, 60.0);			  // regression guard against hangs
	const NavPath path =
		nav->findPath(Vector3(-130.0f, 0.0f, -130.0f), Vector3(130.0f, 0.0f, 130.0f));
	ASSERT_TRUE(path.isValid());
	EXPECT_FALSE(path.isPartial());
	EXPECT_GT(path.getLength(), 360.0f);  // at least the diagonal
}

TEST(NavMeshLargeSceneTest, SceneBakeHonorsContributionsAndSkipsClutter) {
	Scene scene;
	scene.init(nullptr);
	// 80 m ground with props, as in the reported hang.
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendArena(verts, indices, 80.0f, 30);
	addStatic(scene, hostMesh(verts, indices));

	// A dense "grass" mesh marked Ignore: 160k triangles that must not be
	// rasterized (they used to swamp the bake).
	std::vector<Vector3> grassVerts;
	std::vector<uint32_t> grassIndices;
	appendTerrain(grassVerts, grassIndices, 80.0f, 0.2f);
	for (Vector3& v : grassVerts) v.y += 0.3f;
	addStatic(scene, hostMesh(grassVerts, grassIndices), NavContribution::Ignore);

	// A transparent "water" slab is excluded automatically.
	std::vector<Vector3> waterVerts;
	std::vector<uint32_t> waterIndices;
	appendBox(waterVerts, waterIndices, {10.0f, 2.0f, 10.0f}, {20.0f, 2.2f, 20.0f});
	auto water = Material::create();
	water->setBlendMode(BlendMode::Transparent);
	addStatic(scene, hostMesh(waterVerts, waterIndices), NavContribution::Auto,
			  water);

	// A wide, low "rock" marked Obstacle: blocks, but its top is not walkable.
	std::vector<Vector3> rockVerts;
	std::vector<uint32_t> rockIndices;
	appendBox(rockVerts, rockIndices, {-30.0f, 0.0f, -30.0f}, {-20.0f, 3.0f, -20.0f});
	addStatic(scene, hostMesh(rockVerts, rockIndices), NavContribution::Obstacle);

	const auto start = std::chrono::steady_clock::now();
	const _ref<NavMesh> nav = NavMesh::buildFromScene(&scene);
	const double seconds = std::chrono::duration<double>(
							   std::chrono::steady_clock::now() - start)
							   .count();
	ASSERT_TRUE(nav->isValid());
	EXPECT_LT(seconds, 30.0);

	// Ground under the water is walkable (water itself was skipped).
	const auto underWater =
		nav->findNearestPoint(Vector3(15.0f, 1.0f, 15.0f), Vector3(0.5f, 3.0f, 0.5f));
	ASSERT_TRUE(underWater.has_value());
	EXPECT_LT(underWater->position.y, 2.0f);
	// Nothing walkable on top of the obstacle rock.
	const auto onRock =
		nav->findNearestPoint(Vector3(-25.0f, 3.0f, -25.0f), Vector3(1.0f, 0.5f, 1.0f));
	EXPECT_FALSE(onRock.has_value());
}

TEST(NavMeshLargeSceneTest, RejectsTileGridsBeyondDetourLimits) {
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendBox(verts, indices, {0.0f, -1.0f, 0.0f}, {5000.0f, 0.0f, 5000.0f});
	NavMeshBuildSettings tiny;
	tiny.tileSize = 16;	 // 5 km / 4.8 m tiles: over a million tiles
	EXPECT_THROW(NavMesh::build(verts, indices, tiny), std::invalid_argument);
	NavMeshBuildSettings bad;
	bad.tileSize = 4;
	EXPECT_THROW(NavMesh::build(verts, indices, bad), std::invalid_argument);
}

TEST(NavMeshLargeSceneTest, TiledMeshSurvivesSerializationRoundTrip) {
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	appendArena(verts, indices, 80.0f, 10);
	const _ref<NavMesh> nav = NavMesh::build(verts, indices);
	const std::vector<uint8_t> bytes = nav->serialize();
	const _ref<NavMesh> loaded = NavMesh::deserialize(bytes.data(), bytes.size());
	ASSERT_TRUE(loaded && loaded->isValid());
	EXPECT_EQ(loaded->getTileCount(), nav->getTileCount());
	EXPECT_TRUE(loaded->findPath(Vector3(-35, 0, -35), Vector3(35, 0, 35)).isValid());
}
