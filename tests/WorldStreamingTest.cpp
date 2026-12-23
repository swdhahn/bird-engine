#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>

#include "physics/CollisionShape.h"
#include "physics/PhysicsServer.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Scene.h"
#include "world/WorldStreamer.h"

using namespace bird;

namespace {

/** What the fake loader observed. */
struct LoaderLog {
	std::atomic<int> loads{0};
	int activeCells = 0;
	int deactivations = 0;
	int updates = 0;
};

/** Adds three objects, one per activate() call. */
class FakeContent : public CellContent {
   public:
	explicit FakeContent(LoaderLog& log) : m_log(log) {}
	bool activate(Scene& cell) override {
		cell.addChild(_own_mk<WorldObject>());
		if (++m_steps < 3) return false;
		m_log.activeCells++;
		return true;
	}
	void deactivate(Scene&) override {
		m_log.deactivations++;
		if (m_steps == 3) m_log.activeCells--;
	}

   private:
	LoaderLog& m_log;
	int m_steps = 0;
};

class FakeLoader : public CellLoader {
   public:
	explicit FakeLoader(LoaderLog& log) : m_log(log) {}
	bool hasCell(const CellCoord& coord) const override {
		return coord.x >= -2;
	}
	std::unique_ptr<CellContent> load(
			const CellCoord& coord, const CancellationToken&) const override {
		m_log.loads++;
		if (coord == CellCoord{1, 1}) throw std::runtime_error("damaged");
		return std::make_unique<FakeContent>(m_log);
	}
	void update(const WorldVector3&) override {
		m_log.updates++;
	}

   private:
	LoaderLog& m_log;
};

class WorldStreamingTest : public ::testing::TestWithParam<uint32_t> {
   protected:
	WorldStreamingTest() {
		auto component = _own_mk<WorldStreamer>(GetParam());
		streamer = component.get();
		root->addComponent(std::move(component));
		root->init(nullptr);
		StreamingLayerSettings settings;
		settings.name = "fake";
		settings.grid.cellSize = 100.0;
		settings.loadRadius = 120.0f;
		layer = streamer->addLayer(settings, std::make_unique<FakeLoader>(log));
	}

	CellState state(int32_t x, int32_t z) const {
		return streamer->getCellState(layer, x, z);
	}

	LoaderLog log;
	_own<Scene> root = _own_mk<Scene>();
	WorldStreamer* streamer = nullptr;
	uint32_t layer = 0;
};

}  // namespace

TEST(WorldGrid, MapsPositionsToCells) {
	WorldGrid grid;
	grid.origin = WorldVector3(10.0, 5.0, 0.0);
	grid.cellSize = 100.0;
	EXPECT_EQ(grid.cellAt(WorldVector3(10.0, 0.0, -0.1)), (CellCoord{0, -1}));
	EXPECT_EQ(grid.cellAt(WorldVector3(1.0e9 + 10.0, 0.0, 99.0)), (CellCoord{10000000, 0}));
	EXPECT_EQ(grid.cellOrigin({-1, 2}), WorldVector3(-90.0, 5.0, 200.0));
	EXPECT_DOUBLE_EQ(grid.distanceTo({0, 0}, WorldVector3(50.0, 900.0, 50.0)), 0.0);
	EXPECT_DOUBLE_EQ(grid.distanceTo({0, 0}, WorldVector3(113.0, 0.0, 104.0)), 5.0);
	EXPECT_THROW(grid.cellAt(WorldVector3(1.0e300, 0.0, 0.0)), std::out_of_range);
}

TEST_P(WorldStreamingTest, LoadsAroundTheSourceAndUnloadsWithHysteresis) {
	streamer->finishLoading({WorldVector3(50.0, 0.0, 50.0)});
	EXPECT_EQ(state(0, 0), CellState::Active);
	EXPECT_EQ(state(-1, 1), CellState::Active);
	EXPECT_EQ(state(2, 0), CellState::Unloaded);  // 150 m away
	EXPECT_EQ(state(1, 1), CellState::Failed);
	EXPECT_EQ(log.activeCells, 8);
	EXPECT_EQ(root->getChildren().size(), 8u);
	Scene* cell = streamer->getCellScene(layer, 0, 0);
	ASSERT_NE(cell, nullptr);
	EXPECT_EQ(cell->getChildren().size(), 3u);
	EXPECT_TRUE(cell->isEphemeral());
	EXPECT_GT(log.updates, 0);

	// Cell (-1, 0) is now 140 m away: past the load radius, inside the
	// unload radius (150 m), so it stays.
	streamer->finishLoading({WorldVector3(140.0, 0.0, 50.0)});
	EXPECT_EQ(state(-1, 0), CellState::Active);
	EXPECT_EQ(state(2, 0), CellState::Active);
	streamer->finishLoading({WorldVector3(160.0, 0.0, 50.0)});
	EXPECT_EQ(state(-1, 0), CellState::Unloaded);
	EXPECT_EQ(static_cast<size_t>(log.activeCells), root->getChildren().size());
}

TEST_P(WorldStreamingTest, SkipsCellsWithoutContentAndServesSeveralSources) {
	streamer->finishLoading({WorldVector3(-250.0, 0.0, 50.0), WorldVector3(5050.0, 0.0, 50.0)});
	EXPECT_EQ(state(-2, 0), CellState::Active);
	EXPECT_EQ(state(-3, 0), CellState::Unloaded);  // the loader has no such cell
	EXPECT_EQ(state(50, 0), CellState::Active);
}

TEST_P(WorldStreamingTest, PinnedCellsStay) {
	streamer->setCellPinned(layer, 0, 0, true);
	streamer->finishLoading({WorldVector3(5000.0, 0.0, 0.0)});
	EXPECT_EQ(state(0, 0), CellState::Active);
	streamer->setCellPinned(layer, 0, 0, false);
	streamer->finishLoading({WorldVector3(5000.0, 0.0, 0.0)});
	EXPECT_EQ(state(0, 0), CellState::Unloaded);
}

TEST_P(WorldStreamingTest, RemovingTheStreamerUnloadsEverything) {
	streamer->finishLoading({WorldVector3(50.0, 0.0, 50.0)});
	root->removeComponent(streamer);
	EXPECT_EQ(log.activeCells, 0);
	EXPECT_TRUE(root->getChildren().empty());
}

TEST_P(WorldStreamingTest, SurvivesFastTravel) {
	// Cells are abandoned while queued, loading and activating.
	for (int i = 0; i < 200; i++) streamer->update({WorldVector3(i * 90.0, 0.0, 50.0)});
	streamer->finishLoading({WorldVector3(50.0, 0.0, 50.0)});
	EXPECT_EQ(log.activeCells, 8);
	EXPECT_EQ(root->getChildren().size(), 8u);
}

TEST_P(WorldStreamingTest, ValidatesLayers) {
	StreamingLayerSettings settings;
	EXPECT_THROW(streamer->addLayer(settings, nullptr), std::invalid_argument);
	settings.loadRadius = -1.0f;
	EXPECT_THROW(
			streamer->addLayer(settings, std::make_unique<FakeLoader>(log)), std::invalid_argument);
	settings.loadRadius = 100.0f;
	settings.unloadRadius = 50.0f;
	EXPECT_THROW(
			streamer->addLayer(settings, std::make_unique<FakeLoader>(log)), std::invalid_argument);
	EXPECT_THROW(streamer->getCellState(9, 0, 0), std::out_of_range);
}

INSTANTIATE_TEST_SUITE_P(Threads, WorldStreamingTest, ::testing::Values(0u, 1u, 4u));

TEST(SceneLifecycle, ReattachedScenesReviveTheirChildren) {
	PhysicsServer server{PhysicsServerSettings{8 * 1024 * 1024, 1}};
	auto root = _own_mk<Scene>();
	auto level = _own_mk<Scene>();
	level->_deferChildren();
	auto object = _own_mk<WorldObject>();
	auto body = _own_mk<RigidBodyComponent>(CollisionShape::sphere(0.5f));
	RigidBodyComponent* raw = body.get();
	object->addComponent(std::move(body));
	level->addChild(std::move(object));
	EXPECT_FALSE(raw->isInWorld());
	EXPECT_FALSE(level->ownsPhysicsWorld());

	Scene* attached = level.get();
	root->addChild(std::move(level));
	EXPECT_TRUE(raw->isInWorld());
	EXPECT_FALSE(attached->ownsPhysicsWorld());

	_own<WorldObject> detached = root->detachChild(attached);
	EXPECT_FALSE(raw->isInWorld());
	root->addChild(std::move(detached));
	EXPECT_TRUE(raw->isInWorld());
}
