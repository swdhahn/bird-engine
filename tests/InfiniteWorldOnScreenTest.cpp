#include <gtest/gtest.h>

#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "GLTestContext.h"
#include "InfiniteWorldFixture.h"
#include "physics/PhysicsServer.h"
#include "scene/Scene.h"
#include "world/StreamedWorld.h"
#include "world/TerrainTileSource.h"

using namespace bird;

namespace {

/** Levels whose visible chunks cover a point. */
int coveringLevels(const StreamedWorld& world, const WorldVector3& point) {
	int covering = 0;
	const TerrainTileSource& source = *world.getTerrainSource();
	for (uint32_t level = 0; level < source.levels().size(); level++) {
		const WorldGrid grid = source.grid(level);
		const CellCoord coord = grid.cellAt(point);
		Scene* cell = world.getCellScene(level, coord.x, coord.z);
		if (cell == nullptr || !cell->isVisible()) continue;
		const WorldVector3 local = point - grid.cellOrigin(coord);
		const uint32_t chunks =
				level == 0 ? 2 : source.levels()[level].quads / source.levels()[level].chunkQuads;
		const double size = grid.cellSize / chunks;
		const std::string name = "Terrain Chunk " + std::to_string(int(local.x / size)) + "," +
								 std::to_string(int(local.z / size));
		for (auto& child : cell->getChildren()) {
			if (child->getName() == name && child->isVisible()) covering++;
		}
	}
	return covering;
}

}  // namespace

/** Terrain materials need a graphics context; the name lets CI and tools single these out. */
using InfiniteWorldOnScreen = InfiniteWorld;

TEST_F(InfiniteWorldOnScreen, LevelsCoverTheGroundWithoutHolesOrOverlap) {
	const GLTestContext context;
	if (!context.available()) GTEST_SKIP() << "no OpenGL context: " << context.error();
	PhysicsServer physics{PhysicsServerSettings{16 * 1024 * 1024, 2}};
	write(blendedWorld());
	Scene root;
	root.init(nullptr);
	auto component = _own_mk<StreamedWorld>(directory, 2u);
	StreamedWorld& world = *component;
	root.addComponent(std::move(component));
	ASSERT_EQ(world.getLayerCount(), 6u);  // four of terrain, two of objects

	std::mt19937 random(3);
	std::uniform_real_distribution<double> angle(0.0, 6.283), radius(0.0, 1.0);
	const auto samples = [&](const WorldVector3& eye) {
		std::vector<WorldVector3> points;
		for (int i = 0; i < 400; i++) {
			const double a = angle(random), r = 1990.0 * radius(random) * radius(random);
			points.push_back(eye + WorldVector3(r * std::cos(a), 0.0, r * std::sin(a)));
		}
		return points;
	};
	WorldVector3 eye(-500.0, 0.0, 30.0);
	world.finishLoading({eye});
	EXPECT_EQ(world.getStats().failed, 0u);
	for (const WorldVector3& point : samples(eye)) {
		EXPECT_EQ(coveringLevels(world, point), 1) << point.x << "," << point.z;
	}
	// In flight, a coarser level always fills in for a finer one.
	world.setBudgetMilliseconds(0.2f);
	for (int frame = 0; frame < 120; frame++) {
		eye.x += 10.0;
		world.update({eye});
		for (int i = 0; i < 10; i++) {
			const double a = angle(random), r = 1200.0 * radius(random);
			const WorldVector3 point = eye + WorldVector3(r * std::cos(a), 0.0, r * std::sin(a));
			EXPECT_GE(coveringLevels(world, point), 1) << frame;
		}
	}
	world.finishLoading({eye});
	for (const WorldVector3& point : samples(eye)) {
		EXPECT_EQ(coveringLevels(world, point), 1) << point.x << "," << point.z;
	}
	EXPECT_GT(world.getUnloadCount(), 0u);

	// The ground is known before and after it loads, and is the same.
	const double before = world.getGroundHeight(90000.0, -70000.0);
	EXPECT_EQ(world.getTerrainAt(WorldVector3(90000.0, 0.0, -70000.0)), nullptr);
	world.finishLoading({WorldVector3(90000.0, 0.0, -70000.0)});
	ASSERT_NE(world.getTerrainAt(WorldVector3(90000.0, 0.0, -70000.0)), nullptr);
	EXPECT_NEAR(world.getGroundHeight(90000.0, -70000.0), before, 1e-3);

	// Objects stream there although no terrain file exists.
	auto object = _own_mk<WorldObject>();
	object->setName("Camp");
	object->setWorldPosition(WorldVector3(90000.0, before, -70000.0));
	WorldObject* camp = object.get();
	root.addChild(std::move(object));
	world.streamObject(camp);
	EXPECT_EQ(world.getManifest().objects.cells.size(), 1u);
	EXPECT_EQ(WorldManifest::parse(world.getManifest().toJson(), "saved").mode, WorldMode::Blended);
	root.deinit();
}
