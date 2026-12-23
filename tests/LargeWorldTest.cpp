#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <vector>

#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageScatter.h"
#include "foliage/FoliageSystem.h"
#include "navigation/NavMesh.h"
#include "physics/CollisionShape.h"
#include "physics/PhysicsServer.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "renders/DebugDraw.h"
#include "renders/generic/Bounds.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "renders/generic/RenderOrigin.h"
#include "scene/Camera.h"
#include "scene/Scene.h"
#include "scene/SpatialPartition.h"
#include "scene/components/ParticleEmitter.h"
#include "terrain/HeightField.h"
#include "terrain/TerrainSplatMap.h"

using namespace bird;

namespace {

/** 10,000 km from the world origin, where a float resolves one whole meter. */
const WorldVector3 kFar(1.0e7 + 0.25, 12.0, -1.0e7 - 0.75);

const WorldVector3 kOrigin = renderOriginFor(WorldVector3(0.0), kFar);

void expectNear(const WorldVector3& a, const WorldVector3& b, double tolerance) {
	EXPECT_NEAR(a.x, b.x, tolerance);
	EXPECT_NEAR(a.y, b.y, tolerance);
	EXPECT_NEAR(a.z, b.z, tolerance);
}

}  // namespace

TEST(LargeWorld, RenderOriginSnapsToTheGridAndResistsJitter) {
	EXPECT_EQ(renderOriginFor(WorldVector3(0.0), WorldVector3(2000.0, 0.0, -2000.0)),
			WorldVector3(0.0));
	EXPECT_EQ(glm::mod(kOrigin, RENDER_ORIGIN_GRID), WorldVector3(0.0));
	EXPECT_LE(glm::length(kFar - kOrigin), RENDER_ORIGIN_GRID);
	// Crossing back and forth over a cell's middle keeps the origin.
	const WorldVector3 moved = renderOriginFor(WorldVector3(0.0), WorldVector3(2049.0, 0.0, 0.0));
	EXPECT_EQ(moved, WorldVector3(2048.0, 0.0, 0.0));
	EXPECT_EQ(renderOriginFor(moved, WorldVector3(900.0, 0.0, 0.0)), moved);
	const Vector3 wrapped = wrappedRenderOrigin(kOrigin);
	EXPECT_GE(wrapped.z, 0.0f);
	EXPECT_LT(wrapped.x, static_cast<float>(RENDER_ORIGIN_WRAP));
	EXPECT_EQ(std::fmod(wrapped.x, 2048.0f), 0.0f);
}

TEST(LargeWorld, RenderMatricesKeepSubMillimetreSteps) {
	WorldObject object;
	object.setWorldPosition(kFar);
	object.updateTransformationMatrix();
	const Vector3 before(object.getRenderMatrix(kOrigin)[3]);
	object.translate(WorldVector3(0.0005, 0.0, 0.0));
	object.updateTransformationMatrix();
	const Vector3 after(object.getRenderMatrix(kOrigin)[3]);
	EXPECT_NEAR(after.x - before.x, 0.0005f, 0.00013f);
	expectNear(kOrigin + before, kFar, 1e-4);

	Camera camera(640, 480);
	camera.setWorldPosition(kFar + WorldVector3(0.0, 0.0, 5.0));
	const Vector4 seen = camera.getViewMatrix(kOrigin) * Vector4(before, 1.0f);
	EXPECT_NEAR(seen.x, 0.0f, 1e-3f);
	EXPECT_NEAR(seen.z, -5.0f, 1e-3f);
}

TEST(LargeWorld, PartitionsCullRelativeToTheOrigin) {
	const Matrix4 view = glm::lookAt(Vector3(kFar - kOrigin),
			Vector3(kFar - kOrigin) + Vector3(0.0f, 0.0f, -1.0f), Vector3(0.0f, 1.0f, 0.0f));
	const Frustum frustum = Frustum::fromViewProjection(
			glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 200.0f) * view);
	for (SpatialPartitionKind kind :
			{SpatialPartitionKind::Flat, SpatialPartitionKind::HashedGrid}) {
		SpatialPartitionSettings settings;
		settings.kind = kind;
		auto partition = SpatialPartition::create(settings);
		int ahead = 0;
		int behind = 0;
		int nearOrigin = 0;
		const AABB unit{Vector3(-0.5f), Vector3(0.5f)};
		partition->insert(WorldAABB(unit, kFar + WorldVector3(0.0, 0.0, -20.0)), &ahead);
		partition->insert(WorldAABB(unit, kFar + WorldVector3(0.0, 0.0, 20.0)), &behind);
		partition->insert(WorldAABB(unit, WorldVector3(0.0, 0.0, -20.0)), &nearOrigin);
		std::vector<void*> out;
		partition->queryFrustum(frustum, kOrigin, out);
		EXPECT_EQ(out, std::vector<void*>{&ahead});
	}
}

TEST(LargeWorld, PhysicsRaycastsAndSimulatesFarOut) {
	PhysicsServer server{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	auto root = _own_mk<Scene>();
	const auto add = [&](CollisionShape shape, const WorldVector3& position, MotionType type) {
		RigidBodySettings settings;
		settings.motionType = type;
		auto object = _own_mk<WorldObject>();
		object->addComponent(_own_mk<RigidBodyComponent>(std::move(shape), settings));
		object->setWorldPosition(position);
		WorldObject* raw = object.get();
		root->addChild(std::move(object));
		return raw;
	};
	add(CollisionShape::box({50, 1, 50}), kFar, MotionType::Static);
	WorldObject* ball = add(
			CollisionShape::sphere(0.5f), kFar + WorldVector3(3.0, 3.0, 0.0), MotionType::Dynamic);

	const auto hit = root->getPhysicsWorld()->raycast(
			kFar + WorldVector3(0.125, 10.0, 0.125), Vector3(0.0f, -1.0f, 0.0f), 100.0f);
	ASSERT_TRUE(hit.has_value());
	EXPECT_NEAR(hit->distance, 9.0f, 1e-3f);
	for (int i = 0; i < 180; i++) server.step(1.0f / 60.0f);
	expectNear(ball->getWorldPosition(), kFar + WorldVector3(3.0, 1.5, 0.0), 0.03);
}

TEST(LargeWorld, FoliageAnswersInWorldCoordinates) {
	auto prototype = FoliagePrototype::fromMeshes(
			{createMeshFromArrays({-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
					{0, 1, 2}, std::make_shared<Material>())});
	prototype->setCollision(FoliageCollisionKind::Capsule, 0.3f, 2.0f);
	FoliageSystem far;
	far.setOrigin(kFar);
	const uint32_t id = far.addPrototype(prototype);
	const HeightField field(65, 65, 1.0f);
	const TerrainSplatMap splat(16, 16);
	FoliageScatterSettings scatter;
	scatter.density = 0.05f;
	scatter.minScale = 1.0f;
	scatter.maxScale = 1.0f;
	for (const FoliageInstance& plant : foliage::scatter(field, splat, Vector3(0.0f), scatter, 0)) {
		far.addInstance(id, kFar + plant.position, 0.0f, plant.scale);
	}
	ASSERT_GT(far.getInstanceCount(id), 10u);
	EXPECT_THROW(far.setOrigin(WorldVector3(0.0)), std::logic_error);
	expectNear(far.getInstancePosition(id, 0),
			kFar + foliage::scatter(field, splat, Vector3(0.0f), scatter, 0)[0].position, 1e-5);

	const WorldVector3 plant = far.getInstancePosition(id, 0);
	const auto hit =
			far.raycast(plant + WorldVector3(0.0, 1.0, 1.0), Vector3(0.0f, 0.0f, -1.0f), 5.0f);
	ASSERT_TRUE(hit.has_value());
	EXPECT_NEAR(hit->distance, 0.7f, 1e-3f);
	EXPECT_EQ(far.removeInstancesInRadius(plant, 0.01f), 1u);

	// Culling accepts a view expressed relative to any origin.
	FoliageView view;
	const Vector3 eye(kFar + WorldVector3(32.0, 2.0, 70.0) - kOrigin);
	const Matrix4 projection = glm::perspective(glm::radians(70.0f), 1.0f, 0.1f, 300.0f);
	view.frustum = Frustum::fromViewProjection(
			projection * glm::lookAt(eye, eye + Vector3(0.0f, 0.0f, -1.0f), Vector3(0, 1, 0)));
	view.origin = kOrigin;
	view.cameraPosition = eye;
	view.projectionScale = projection[1][1];
	std::vector<FoliageDraw> draws;
	far.buildDrawList(view, {false}, draws, nullptr);
	EXPECT_FALSE(draws.empty());
	view.origin = WorldVector3(0.0);
	draws.clear();
	far.buildDrawList(view, {false}, draws, nullptr);
	EXPECT_TRUE(draws.empty());
}

TEST(LargeWorld, NavMeshQueriesUseItsOrigin) {
	const std::vector<Vector3> vertices{{-20, 0, -20}, {20, 0, -20}, {20, 0, 20}, {-20, 0, 20}};
	const auto mesh = NavMesh::build(vertices, {0, 2, 1, 0, 3, 2}, NavMeshBuildSettings{}, kFar);
	ASSERT_NE(mesh, nullptr);
	const auto snapped = mesh->findNearestPoint(kFar + WorldVector3(5.0, 1.0, 5.0));
	ASSERT_TRUE(snapped.has_value());
	expectNear(snapped->position, kFar + WorldVector3(5.0, 0.0, 5.0), 0.3);
	const auto restored = NavMesh::deserialize(mesh->serialize().data(), mesh->serialize().size());
	ASSERT_NE(restored, nullptr);
	EXPECT_TRUE(
			restored->findPath(kFar + WorldVector3(-10.0, 0.0, 0.0),
							kFar + WorldVector3(10.0, 0.0, 0.0))
					.isValid());
}

TEST(LargeWorld, ParticlesAndDebugLinesStayPrecise) {
	WorldObject owner;
	owner.setWorldPosition(kFar);
	owner.updateTransformationMatrix();
	ParticleEmitter emitter(4);
	emitter.setWorldObject(&owner);
	emitter.setSpawnRate(0.0f);
	emitter.setGravity(Vector3(0.0f));
	emitter.setInitialSpeedRange(0.0f, 0.0f);
	emitter.setLifetimeRange(10.0f, 10.0f);
	emitter.emitBurst(1);
	expectNear(emitter.getWorldBounds().center(), kFar, 1e-3);
	// The emitter leaves; its world-space particle stays behind.
	owner.setWorldPosition(kFar + WorldVector3(3000.0, 0.0, 0.0));
	owner.updateTransformationMatrix();
	emitter.step(0.016f);
	expectNear(emitter.getWorldBounds().center(), kFar, 1e-3);

	DebugDrawList draw;
	draw.setOrigin(kOrigin);
	draw.line(kFar, kFar + WorldVector3(0.001, 0.0, 0.0), Vector4(1.0f));
	draw.setOrigin(kOrigin + WorldVector3(RENDER_ORIGIN_GRID, 0.0, 0.0));
	expectNear(draw.getOrigin() + draw.vertices()[0].position, kFar, 1e-3);
	EXPECT_NEAR(draw.vertices()[1].position.x - draw.vertices()[0].position.x, 0.001f, 3e-4f);
}
