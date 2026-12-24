#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "InfiniteWorldFixture.h"
#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageSystem.h"
#include "physics/PhysicsServer.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "scene/Scene.h"
#include "terrain/HeightField.h"
#include "terrain/TerrainGenerator.h"
#include "terrain/TerrainPackage.h"
#include "world/FoliageCellLoader.h"
#include "world/StreamedWorld.h"
#include "world/TerrainTileSource.h"

using namespace bird;

namespace {

void expectSharedBorders(const TerrainTile& west, const TerrainTile& east) {
	const int32_t last = static_cast<int32_t>(west.heights->getWidth()) - 1;
	for (int32_t z = 0; z <= last; z++) {
		ASSERT_EQ(west.heights->getSample(last, z), east.heights->getSample(0, z)) << z;
		ASSERT_EQ(west.heights->getSampleNormal(last, z), east.heights->getSampleNormal(0, z)) << z;
	}
	ASSERT_EQ(west.look.splatWidth, east.look.splatWidth);
	const size_t row = west.look.splatWidth * size_t{4};
	for (size_t y = 0; y < west.look.splatHeight; y++) {
		for (size_t c = 0; c < 4; c++) {
			ASSERT_EQ(west.look.splat[(y + 1) * row - 4 + c], east.look.splat[y * row + c]) << y;
		}
	}
}

/** Plains where x < 0; plants only there. */
class HalfPlanted : public TerrainGenerator {
   public:
	void heights(const WorldVector2*, size_t count, float* out) const override {
		std::fill(out, out + count, 3.0f);
	}
	float foliageDensity(uint32_t prototype, const TerrainSurfacePoint& point) const override {
		EXPECT_NEAR(point.height, 3.0f, 1e-3f);
		EXPECT_NEAR(point.normal.y, 1.0f, 1e-5f);
		if (prototype == 1) return 0.25f;
		return point.position.x < 32.0 ? 1.0f : 0.0f;
	}
};

}  // namespace

TEST(WorldNoise, KeepsTheTerrainOfExistingGames) {
	TerrainNoiseSettings settings;
	settings.seed = 11;
	const TerrainNoise smooth(settings);
	settings.ridged = true;
	const TerrainNoise ridged(settings);
	// Recorded before sampleWorld() existed. Compilers round differently in the last digits.
	constexpr float kTolerance = 1.0e-3f;
	EXPECT_NEAR(smooth.sample(0.00f, 0.00f), 5.98075771f, kTolerance);
	EXPECT_NEAR(ridged.sample(0.00f, 0.00f), 18.1743584f, kTolerance);
	EXPECT_NEAR(smooth.sample(12.50f, -31.25f), 4.44342327f, kTolerance);
	EXPECT_NEAR(ridged.sample(12.50f, -31.25f), 11.2253361f, kTolerance);
	EXPECT_NEAR(smooth.sample(1023.00f, 777.00f), -4.2228632f, kTolerance);
	EXPECT_NEAR(ridged.sample(1023.00f, 777.00f), 23.9507694f, kTolerance);
	EXPECT_NEAR(smooth.sample(-4096.50f, 99.00f), -0.656329036f, kTolerance);
	EXPECT_NEAR(ridged.sample(-4096.50f, 99.00f), 5.69620419f, kTolerance);
}

TEST(WorldNoise, NeitherRepeatsNorLosesPrecisionFarAway) {
	TerrainNoiseSettings settings;
	settings.octaves = 4;
	settings.frequency = 0.01f;
	const TerrainNoise noise(settings);
	double difference = 0.0;
	for (int i = 0; i < 200; i++) {
		const double x = i * 13.7, z = i * -7.3;
		difference += std::abs(noise.sampleWorld(x, z) - noise.sampleWorld(x + 25600.0, z));
	}
	EXPECT_GT(difference / 200.0, 2.0);
	for (const double base : {0.0, 1.0e7, -1.0e10, 1.0e11}) {
		float low = 1.0e9f, high = -1.0e9f, step = 0.0f;
		float previous = noise.sampleWorld(base, base);
		for (int i = 1; i < 4000; i++) {
			const float height = noise.sampleWorld(base + i * 0.25, base);
			ASSERT_TRUE(std::isfinite(height));
			step = std::max(step, std::abs(height - previous));
			low = std::min(low, height);
			high = std::max(high, height);
			previous = height;
		}
		EXPECT_LT(step, 1.0f) << base;	// 25 cm apart: no jumps
		EXPECT_GT(high - low, 10.0f) << base;
	}
	settings.seed++;
	EXPECT_NE(TerrainNoise(settings).sampleWorld(12.5, 3.5), noise.sampleWorld(12.5, 3.5));
}

TEST(TerrainGenerators, AreFoundByNameAndCheckTheirParameters) {
	const auto parse = [](const char* text) { return *JsonValue::parse(text); };
	EXPECT_NE(TerrainGeneratorRegistry::create("noise", JsonValue::object()), nullptr);
	const auto custom = TerrainGeneratorRegistry::create("noise",
			parse(R"({"seed": 3, "ridged": true, "groundRules": [{"maxHeight": 0}, {}, {}, {}]})"));
	EXPECT_EQ(custom->getGroundRules()[0].maxHeight, 0.0f);
	for (const char* bad : {R"({"octaves": 40})", R"({"seed": -1})", R"({"ridged": 1})",
				 R"({"groundRules": [{}]})", R"({"frequency": "fast"})"}) {
		EXPECT_THROW(TerrainGeneratorRegistry::create("noise", parse(bad)), std::runtime_error)
				<< bad;
	}
	EXPECT_THROW(TerrainGeneratorRegistry::create("noise", parse(R"({"gain": 2})")),
			std::invalid_argument);
	try {
		TerrainGeneratorRegistry::create("nosie", JsonValue::object());
		FAIL();
	} catch (const std::runtime_error& error) {
		EXPECT_NE(std::string(error.what()).find("known: "), std::string::npos) << error.what();
		EXPECT_NE(std::string(error.what()).find("noise"), std::string::npos) << error.what();
	}
	EXPECT_THROW(TerrainGeneratorRegistry::add("", nullptr), std::invalid_argument);
}

TEST(TerrainGenerators, MountainsRiseWithoutChangingTheLowlands) {
	const auto create = [](const char* text) {
		return TerrainGeneratorRegistry::create("noise", *JsonValue::parse(text));
	};
	const auto hills = create(R"({"seed": 3, "amplitude": 20})");
	const auto highlands = create(R"({"seed": 3, "amplitude": 20, "mountains": {"height": 60}})");
	std::vector<WorldVector2> positions;
	for (int z = 0; z < 60; z++) {
		for (int x = 0; x < 60; x++) positions.emplace_back(x * 150.0, z * 150.0);
	}
	std::vector<float> low(positions.size()), high(positions.size());
	hills->heights(positions.data(), positions.size(), low.data());
	highlands->heights(positions.data(), positions.size(), high.data());
	size_t unchanged = 0, risen = 0;
	for (size_t i = 0; i < low.size(); i++) {
		const float rise = high[i] - low[i];
		ASSERT_GE(rise, 0.0f);
		ASSERT_LE(rise, 60.001f);
		unchanged += rise == 0.0f;
		risen += rise > 30.0f;
	}
	EXPECT_GT(unchanged, low.size() / 4);
	EXPECT_GT(risen, low.size() / 50);
	EXPECT_THROW(create(R"({"mountains": 5})"), std::runtime_error);
	EXPECT_THROW(create(R"({"mountains": {"start": 0.6, "full": 0.5}})"), std::invalid_argument);
}

TEST_F(InfiniteWorld, NeighborsAgreeAtEveryLevelNearAndFar) {
	for (const int32_t far : {0, 160000000}) {	// 0 and 10^10 m
		const auto source = TerrainTileSource::open(directory, smallWorld());
		ASSERT_EQ(source->levels().size(), 4u);
		for (size_t level = 0; level < 4; level++) {
			const int32_t x = far / static_cast<int32_t>(source->levels()[level].cellScale) - 1;
			const auto west = source->tile(level, {x, -3});
			const auto east = source->tile(level, {x + 1, -3});
			expectSharedBorders(*west, *east);
			EXPECT_GT(west->heights->getMaxHeight() - west->heights->getMinHeight(), 0.5f);
			// Levels show the same ground where their samples coincide.
			if (level == 0) continue;
			const WorldVector3 corner = source->grid(level).cellOrigin({x, -3});
			EXPECT_EQ(west->heights->getSample(0, 0),
					source->tile(0, source->grid(0).cellAt(corner))->heights->getSample(0, 0));
		}
	}
}

TEST_F(InfiniteWorld, ACellIsTheSameOnEveryVisit) {
	const auto first = TerrainTileSource::open(directory, smallWorld());
	const auto second = TerrainTileSource::open(directory, smallWorld());
	const auto expected = first->tile(0, {4, -9});
	// The other way round, from several threads, with the cell forgotten in between.
	std::vector<std::thread> threads;
	std::atomic<int> differing{0};
	for (int t = 0; t < 4; t++) {
		threads.emplace_back([&] {
			for (int32_t i = 40; i >= -40; i--) {
				const auto tile = second->tile(0, {i, -9});
				if (i == 4 && (tile->heights->getSamples() != expected->heights->getSamples() ||
									  tile->look.splat != expected->look.splat)) {
					differing++;
				}
			}
		});
	}
	for (std::thread& thread : threads) thread.join();
	EXPECT_EQ(differing, 0);
	EXPECT_EQ(second->tile(0, {4, -9})->heights->getSamples(), expected->heights->getSamples());
	EXPECT_EQ(second->tile(0, {4, -9}), second->tile(0, {4, -9}));	// remembered
}

TEST_F(InfiniteWorld, GeneratedGroundMeetsTerrainFiles) {
	const WorldManifest world = blendedWorld();
	const auto source = TerrainTileSource::open(directory, world);
	const auto handmade = terrain_package::heightField(terrain_package::load(
			WorldManifest::cellPath(directory, {1, 0}, WorldManifest::kTerrainSuffix)));
	EXPECT_EQ(source->tile(0, {1, 0})->heights->getSamples(), handmade->getSamples());
	EXPECT_TRUE(source->tile(0, {1, 0})->authored);

	// Along every kind of border, at full detail and on the horizon.
	for (size_t level = 0; level < 2; level++) {
		const auto at = [&](int32_t x, int32_t z) { return source->tile(level, {x, z}); };
		const auto heightsMeet = [&](int32_t x, int32_t z) {
			const auto a = at(x, z), b = at(x + 1, z);
			const float size = a->heights->getSizeX();
			for (float along = 0.0f; along <= size; along += 8.0f) {
				EXPECT_NEAR(a->heights->getHeightAt(size, along), b->heights->getHeightAt(0, along),
						level == 0 ? 0.0f : 2.0f)
						<< level << " " << x << "," << z << " " << along;
			}
		};
		for (const auto& [x, z] : {std::pair{-1, 0}, {1, 0}, {0, 1}, {-1, 1}, {-2, 0}, {0, -1}}) {
			heightsMeet(x, z);
		}
	}
	// Normals too: the file's border sees the generated samples beyond it.
	const auto west = source->tile(0, {-1, 0}), island = source->tile(0, {0, 0});
	for (int32_t z = 0; z <= 16; z++) {
		EXPECT_EQ(west->heights->getSampleNormal(16, z), island->heights->getSampleNormal(0, z));
	}

	// No jump anywhere: walk rings around the island, corners included.
	WorldManifest plain = world;
	plain.mode = WorldMode::Generated;
	plain.terrain.cells = plain.horizon.cells = {};
	const auto untouched = TerrainTileSource::open(directory, plain);
	const auto steepest = [](const TerrainTile& tile) {
		float step = 0.0f;
		for (int32_t z = 0; z <= 16; z++) {
			for (int32_t x = 0; x < 16; x++) {
				step = std::max(step, std::abs(tile.heights->getSample(x + 1, z) -
											   tile.heights->getSample(x, z)));
				step = std::max(step, std::abs(tile.heights->getSample(z, x + 1) -
											   tile.heights->getSample(z, x)));
			}
		}
		return step;
	};
	for (int32_t z = -1; z <= 2; z++) {
		for (int32_t x = -1; x <= 2; x++) {
			EXPECT_LT(steepest(*source->tile(0, {x, z})), 45.0f) << x << "," << z;
		}
	}
	// Nothing changes beyond the blend width (40 m of a 64 m cell).
	const auto bent = source->tile(0, {-1, 0}), free = untouched->tile(0, {-1, 0});
	for (int32_t x = 0; x <= 16; x++) {
		const bool reached = 64 - x * 4 < 40;
		EXPECT_EQ(bent->heights->getSample(x, 5) != free->heights->getSample(x, 5), reached) << x;
	}
	EXPECT_EQ(source->tile(0, {-2, 0})->look.splat, untouched->tile(0, {-2, 0})->look.splat);
	// The ground layers blend as well: the island is layer 3 throughout.
	const size_t borderTexel = 9 * 4 - 1;
	EXPECT_EQ(bent->look.splat[borderTexel], 255);

	// Rings show the island from its horizon files.
	const auto ring = source->tile(2, {0, 0});
	EXPECT_NEAR(ring->heights->getSample(10, 4), handmade->getSample(4, 8), 1e-3f);
}

TEST_F(InfiniteWorld, HeightsWithoutATileMatchTheTile) {
	const auto source = TerrainTileSource::open(directory, blendedWorld());
	const WorldGrid grid = source->grid(0);
	// Inside a file, within its blend width, and far beyond.
	for (const CellCoord coord : {CellCoord{0, 0}, {-1, 0}, {2, 1}, {-1, -1}, {900, -700}}) {
		const auto tile = source->tile(0, coord);
		const WorldVector3 corner = grid.cellOrigin(coord);
		for (const auto& [x, z] :
				{std::pair{0.0, 0.0}, {13.7, 2.2}, {31.0, 63.9}, {4.0, 8.0}, {63.99, 0.01}}) {
			EXPECT_NEAR(source->heightAt(corner.x + x, corner.z + z),
					grid.origin.y + tile->heights->getHeightAt(
											static_cast<float>(x), static_cast<float>(z)),
					2e-3)
					<< coord.x << "." << coord.z << " " << x << "," << z;
		}
	}
}

TEST_F(InfiniteWorld, RejectsGroundThatCannotBeRight) {
	class Broken : public HalfPlanted {
	   public:
		void heights(const WorldVector2*, size_t count, float* out) const override {
			std::fill(out, out + count, std::nanf(""));
		}
	};
	const TerrainTileSource broken(directory, smallWorld(), std::make_unique<Broken>());
	EXPECT_THROW(broken.tile(0, {0, 0}), std::runtime_error);
	EXPECT_THROW(broken.tile(0, {0, 0}), std::runtime_error);  // not remembered as success
	EXPECT_THROW(TerrainTileSource(directory, smallWorld(), nullptr), std::invalid_argument);

	WorldManifest world = blendedWorld();
	world.ground.tileQuads = 32;
	EXPECT_THROW(TerrainTileSource::open(directory, world)->tile(0, {0, 0}), std::runtime_error);

	WorldManifest handmade = blendedWorld();
	handmade.mode = WorldMode::Handmade;
	const auto finite = TerrainTileSource::open(directory, handmade);
	EXPECT_EQ(finite->levels().size(), 2u);
	EXPECT_FALSE(finite->hasCell(0, {5, 5}));
	EXPECT_THROW(finite->tile(0, {5, 5}), std::out_of_range);
	EXPECT_THROW(finite->heightAt(-10.0, 0.0), std::out_of_range);
}

TEST(InfiniteManifest, RoundTripsAndRejectsContradictions) {
	WorldManifest world;
	JsonValue parameters = JsonValue::object();
	parameters.set("seed", 9);
	world.makeInfinite("noise", std::move(parameters));
	world.ground.look.layers[2].albedoPath = "assets/textures/rock.png";
	const std::string json = world.toJson();
	const WorldManifest read = WorldManifest::parse(json, "test");
	EXPECT_EQ(read.toJson(), json);
	EXPECT_EQ(read.mode, WorldMode::Generated);
	EXPECT_EQ(read.ringRadii, world.ringRadii);
	EXPECT_EQ(read.ground.look.layers[2].albedoPath, "assets/textures/rock.png");

	const auto broken = [&json](const std::string& from, const std::string& to) {
		std::string text = json;
		const size_t at = text.find(from);
		EXPECT_NE(at, std::string::npos) << from;
		text.replace(at, from.size(), to);
		return text;
	};
	for (const std::string& text :
			{broken("\"generated\"", "\"endless\""), broken("\"cells\": []", "\"cells\": [[0, 0]]"),
					broken("\"tileQuads\": 256", "\"tileQuads\": 100"),
					broken("\"lodLevels\": 4", "\"lodLevels\": 9"),
					broken("\"blendWidth\": 128", "\"blendWidth\": 300"), broken("6144", "16"),
					broken("\"parameters\"", "\"arguments\"")}) {
		EXPECT_THROW(WorldManifest::parse(text, "test"), std::runtime_error) << text;
	}

	// A version 1 manifest has no mode and stays a handmade world.
	std::string old = WorldManifest().toJson();
	old.replace(old.find("\"schema_version\": 2"), 19, "\"schema_version\": 1");
	const size_t mode = old.find("\"mode\"");
	old.replace(mode, old.find('\n', mode) - mode, "\"unused\": 0");
	EXPECT_EQ(WorldManifest::parse(old, "old").mode, WorldMode::Handmade);
}

TEST_F(InfiniteWorld, FoliageFollowsTheGeneratorAndKeepsPaintedPlants) {
	const auto prototype = [] {
		return FoliagePrototype::fromMeshes(
				{createMeshFromArrays({-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
						{0, 1, 2}, std::make_shared<Material>())});
	};
	WorldFoliageRule trees;
	trees.scatter.density = 0.5f;
	WorldFoliageRule thinned = trees;
	thinned.prototype = 1;
	const auto source = std::make_shared<TerrainTileSource>(
			directory, smallWorld(), std::make_unique<HalfPlanted>());
	const FoliageCellLoader loader(
			directory, source, {prototype(), prototype()}, {trees, thinned}, false);
	EXPECT_TRUE(loader.hasCell({123456, -99}));
	const auto grown = loader.grow({0, 0});
	const double all = 64.0 * 64.0 * 0.5;
	EXPECT_NEAR(static_cast<double>(grown[0].size()), all / 2, all * 0.05);
	EXPECT_NEAR(static_cast<double>(grown[1].size()), all / 4, all * 0.05);
	for (const FoliageInstance& plant : grown[0]) EXPECT_LT(plant.position.x, 32.0f);
	EXPECT_TRUE(loader.grow({5, 0})[0].empty());

	const CancellationToken token;
	Scene cell;
	EXPECT_TRUE(loader.load({5, 0}, token)->activate(cell));
	FoliageSystem& foliage = *cell.getFoliageSystem();
	foliage.addInstance(0, WorldVector3(330.0, 3.0, 10.0), 0.0f, 1.0f);
	const FoliageOverrides changes = loader.difference({5, 0}, foliage);
	EXPECT_EQ(changes.prototypes[0].added.size(), 1u);
	EXPECT_TRUE(changes.prototypes[1].removed.empty());
}

TEST_F(InfiniteWorld, GrowsPrototypesThatNoFileHolds) {
	PhysicsServer physics;	// collision shapes need its allocator
	const auto prototype = [] {
		return FoliagePrototype::fromMeshes(
				{createMeshFromArrays({-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
						{0, 1, 2}, std::make_shared<Material>())});
	};
	write(smallWorld());
	auto root = _own_mk<Scene>();
	root->init(nullptr);
	auto created = _own_mk<StreamedWorld>(directory, 0u);
	StreamedWorld* world = created.get();
	FoliageScatterSettings sparse, dense;
	sparse.density = 0.1f;
	dense.density = 0.4f;
	const uint32_t layer = world->growFoliage({prototype(), prototype()}, {sparse, dense}, 40.0f);
	EXPECT_THROW(world->growFoliage({}, {}, 40.0f), std::invalid_argument);
	EXPECT_THROW(world->growFoliage({prototype()}, {}, 40.0f), std::invalid_argument);
	EXPECT_THROW(world->growFoliage({nullptr}, {sparse}, 40.0f), std::invalid_argument);
	EXPECT_THROW(world->growFoliage({prototype()}, {sparse}, 0.0f), std::invalid_argument);
	root->addComponent(std::move(created));
	const WorldVector3 viewer(1000.0, 0.0, -500.0);
	world->finishLoading({viewer});
	const CellCoord here = world->getManifest().grid.cellAt(viewer);
	Scene* cell = world->getCellScene(layer, here.x, here.z);
	ASSERT_NE(cell, nullptr);
	FoliageSystem* foliage = cell->getFoliageSystem();
	ASSERT_NE(foliage, nullptr);
	EXPECT_GT(foliage->getInstanceCount(0), 50u);
	EXPECT_GT(foliage->getInstanceCount(1), 2 * foliage->getInstanceCount(0));
	root->deinit();
}