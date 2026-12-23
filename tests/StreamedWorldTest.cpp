#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageSystem.h"
#include "physics/CharacterControllerComponent.h"
#include "physics/PhysicsServer.h"
#include "physics/RigidBodyComponent.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "scene/Scene.h"
#include "scene/components/MeshComponent.h"
#include "scene/components/ParticleEmitter.h"
#include "serialization/JsonArchive.h"
#include "serialization/SceneSerializer.h"
#include "terrain/TerrainLod.h"
#include "terrain/TerrainMesher.h"
#include "terrain/TerrainPackage.h"
#include "world/FoliageCellLoader.h"
#include "world/ObjectCellLoader.h"
#include "world/StreamedWorld.h"
#include "world/TerrainSplitter.h"
#include "world/TerrainTileSource.h"

using namespace bird;
namespace fs = std::filesystem;

namespace {

/** A directory of its own per test, removed afterwards. */
class WorldFiles : public ::testing::Test {
   protected:
	WorldFiles() {
		const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
		directory = (fs::temp_directory_path() / (std::string("bird_world_") + info->name()))
							.generic_string();
		fs::remove_all(directory);
		fs::create_directories(directory);
	}
	~WorldFiles() override {
		std::error_code ignored;
		fs::remove_all(directory, ignored);
	}
	void writeManifest(const WorldManifest& manifest) const {
		std::ofstream(directory + "/" + WorldManifest::kFileName) << manifest.toJson();
	}

	std::string directory;
};

/** Rolling 3 x 2 tile terrain of 16 quads per tile, layers varying across it. */
format::TerrainFileData rollingTerrain() {
	format::TerrainFileData data;
	data.width = 49;
	data.depth = 33;
	data.spacing = 2.0f;
	data.minHeight = -10.0f;
	data.maxHeight = 30.0f;
	for (uint32_t z = 0; z < data.depth; z++) {
		for (uint32_t x = 0; x < data.width; x++) {
			const double wave = std::sin(x * 0.37) * std::cos(z * 0.23) * 0.5 + 0.5;
			data.heights.push_back(static_cast<uint16_t>(wave * 65535.0));
		}
	}
	data.splatWidth = 31;
	data.splatHeight = 17;
	for (uint32_t i = 0; i < data.splatWidth * data.splatHeight; i++) {
		const uint8_t weight = static_cast<uint8_t>(i * 37 % 256);
		data.splat.insert(data.splat.end(), {weight, static_cast<uint8_t>(255 - weight), 0, 0});
	}
	data.chunkQuads = 16;
	data.lodLevels = 3;
	return data;
}

std::vector<uint8_t> bytesOf(const std::string& path) {
	std::ifstream in(path, std::ios::binary);
	return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

template <typename T>
T* componentOf(WorldObject& object) {
	for (auto& component : object.getComponents()) {
		if (auto* found = dynamic_cast<T*>(component.get())) return found;
	}
	return nullptr;
}

std::shared_ptr<FoliagePrototype> plantPrototype() {
	return FoliagePrototype::fromMeshes(
			{createMeshFromArrays({-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f},
					{0, 1, 2}, std::make_shared<Material>())});
}

terrain_splitter::Settings smallTiles() {
	terrain_splitter::Settings settings;
	settings.tileQuads = 16;
	settings.horizonQuads = 4;
	settings.horizonSplat = 5;
	return settings;
}

}  // namespace

TEST(TerrainTiles, NeighborsAgreeOnHeightsNormalsAndLayers) {
	const format::TerrainFileData whole = rollingTerrain();
	const auto left = terrain_splitter::cutTile(whole, 0, 1, 16, 1, 11);
	const auto right = terrain_splitter::cutTile(whole, 1, 1, 16, 1, 11);
	const auto leftField = terrain_package::heightField(left);
	const auto rightField = terrain_package::heightField(right);
	const auto wholeField = terrain_package::heightField(whole);
	for (int32_t z = 0; z <= 16; z++) {
		EXPECT_EQ(leftField->getSample(16, z), rightField->getSample(0, z));
		EXPECT_EQ(leftField->getSampleNormal(16, z), rightField->getSampleNormal(0, z));
		EXPECT_FLOAT_EQ(leftField->getSample(16, z), wholeField->getSample(16, 16 + z));
		if (z < 16) {
			EXPECT_NEAR(glm::length(leftField->getSampleNormal(16, z) -
									wholeField->getSampleNormal(16, 16 + z)),
					0.0f, 1e-5f);
		}
	}
	for (uint32_t y = 0; y < left.splatHeight; y++) {
		for (uint32_t channel = 0; channel < 4; channel++) {
			EXPECT_EQ(left.splat[((y + 1) * left.splatWidth - 1) * 4 + channel],
					right.splat[y * right.splatWidth * 4 + channel]);
		}
	}
	EXPECT_THROW(terrain_splitter::cutTile(whole, 3, 0, 16, 1, 11), std::invalid_argument);
}

TEST(TerrainTiles, FormatKeepsTheApronAndReadsVersionOne) {
	const auto tile = terrain_splitter::cutTile(rollingTerrain(), 1, 0, 16, 1, 11);
	const std::vector<uint8_t> bytes = format::writeTerrain(tile);
	EXPECT_EQ(format::readTerrain(bytes.data(), bytes.size(), "tile").apron, tile.apron);

	auto bare = tile;
	bare.apron.clear();
	std::vector<uint8_t> old = format::writeTerrain(bare);
	// The presence byte is the first difference between the two files.
	const auto presence = std::mismatch(old.begin(), old.end(), bytes.begin()).first;
	ASSERT_EQ(*presence, 0);
	old.erase(presence);
	old[4] = 1;	 // version
	const auto restored = format::readTerrain(old.data(), old.size(), "old");
	EXPECT_EQ(restored.heights, tile.heights);
	EXPECT_EQ(restored.splat, tile.splat);
	EXPECT_TRUE(restored.apron.empty());

	EXPECT_THROW(format::readTerrain(bytes.data(), bytes.size() - 1, "cut"), std::runtime_error);
	bare.apron.assign(3, 0);
	EXPECT_THROW(format::writeTerrain(bare), std::invalid_argument);
}

TEST(TerrainTiles, LevelsStitchAcrossTilesAsInsideOne) {
	TerrainLodLayout whole;
	whole.chunksX = 8;
	whole.chunksZ = 4;
	whole.chunkSize = 32.0f;
	whole.lodDistance = 20.0f;
	whole.lodLevels = 5;
	const Vector3 viewer(70.0f, 5.0f, 40.0f);
	const TerrainLodSelection expected = TerrainLod::select(whole, viewer, 0.0f, 10.0f);

	TerrainLodLayout half = whole;
	half.chunksX = 4;
	std::vector<uint8_t> grid(32, TerrainLod::kAbsentChunk);
	TerrainLod::levelsByDistance(half, viewer, 0.0f, 10.0f, grid.data(), 8);
	std::vector<uint8_t> alone = grid;
	TerrainLod::levelsByDistance(
			half, viewer - Vector3(128.0f, 0.0f, 0.0f), 0.0f, 10.0f, grid.data() + 4, 8);
	TerrainLod::constrainNeighbors(grid.data(), 8, 4);
	EXPECT_EQ(grid, expected.lods);
	for (uint32_t z = 0; z < 4; z++) {
		for (uint32_t x = 0; x < 8; x++) {
			EXPECT_EQ(TerrainLod::stitchMask(grid.data(), 8, 4, x, z),
					expected.stitchMasks[z * 8 + x]);
		}
	}
	// Missing tiles neither constrain levels nor ask for stitching.
	TerrainLod::constrainNeighbors(alone.data(), 8, 4);
	for (uint32_t z = 0; z < 4; z++) {
		EXPECT_EQ(alone[z * 8 + 4], TerrainLod::kAbsentChunk);
		EXPECT_EQ(TerrainLod::stitchMask(alone.data(), 8, 4, 3, z) & TERRAIN_EDGE_EAST, 0);
	}
}

TEST(TerrainTiles, SkirtHangsFromTheWholeChunkBorder) {
	const HeightField field(9, 5, 2.0f, 7.0f);
	TerrainChunkGeometry chunk = TerrainMesher::buildChunkGeometry(field, 1, 0, 4);
	const size_t surface = chunk.positions.size() / 3;
	TerrainMesher::addChunkSkirt(chunk, 4, 3.0f);
	const size_t vertices = chunk.positions.size() / 3;
	EXPECT_EQ(vertices, surface + 16);
	EXPECT_EQ(chunk.normals.size(), vertices * 3);
	EXPECT_EQ(chunk.uvs.size(), vertices * 2);
	std::set<std::pair<float, float>> feet;
	for (size_t v = surface; v < vertices; v++) {
		const float x = chunk.positions[v * 3], z = chunk.positions[v * 3 + 2];
		EXPECT_FLOAT_EQ(chunk.positions[v * 3 + 1], 4.0f);
		EXPECT_TRUE(x == 0.0f || x == 8.0f || z == 0.0f || z == 8.0f);
		feet.insert({x, z});
	}
	EXPECT_EQ(feet.size(), 16u);
	const std::vector<uint32_t> indices = TerrainMesher::buildSkirtIndices(4);
	EXPECT_EQ(indices.size(), 16u * 12u);  // two triangles per segment, both windings
	for (size_t i = 0; i < indices.size(); i += 3) {
		// A wall triangle spans one segment, never the chunk.
		for (size_t j = 0; j < 3; j++) {
			const size_t a = indices[i + j] * 3, b = indices[i + (j + 1) % 3] * 3;
			ASSERT_LT(a, chunk.positions.size());
			EXPECT_LE(std::abs(chunk.positions[a] - chunk.positions[b]) +
							  std::abs(chunk.positions[a + 2] - chunk.positions[b + 2]),
					2.0f);
		}
	}
}

TEST_F(WorldFiles, SplittingIsRepeatableAndChecksItsInput) {
	const WorldVector3 origin(1.0e7, 4.0, -32.0);
	const auto world =
			terrain_splitter::splitToDirectory(rollingTerrain(), origin, directory, smallTiles());
	EXPECT_EQ(world.terrain.cells.size(), 6u);
	EXPECT_DOUBLE_EQ(world.grid.cellSize, 32.0);
	const std::string tile =
			WorldManifest::cellPath(directory, {2, 1}, WorldManifest::kTerrainSuffix);
	const std::vector<uint8_t> first = bytesOf(tile);
	const auto horizon = terrain_package::load(
			WorldManifest::cellPath(directory, {2, 1}, WorldManifest::kHorizonSuffix));
	EXPECT_EQ(horizon.width, 5u);
	EXPECT_FALSE(horizon.collision);

	// Again, over an existing world: same tiles, and its rules survive.
	WorldManifest edited = world;
	edited.foliage.push_back({});
	writeManifest(edited);
	const auto again =
			terrain_splitter::splitToDirectory(rollingTerrain(), origin, directory, smallTiles());
	EXPECT_EQ(bytesOf(tile), first);
	EXPECT_EQ(again.foliage.size(), 1u);

	terrain_splitter::Settings bad = smallTiles();
	bad.tileQuads = 32;
	EXPECT_THROW(terrain_splitter::splitToDirectory(rollingTerrain(), origin, directory, bad),
			std::invalid_argument);
}

TEST(WorldManifest, RoundTripsAndRejectsMalformedInput) {
	WorldManifest manifest;
	manifest.grid.origin = WorldVector3(1.0e9 + 0.125, 0.0, -5.0);
	manifest.terrain.cells = {{0, 0}, {-3, 7}};
	manifest.trample = true;
	WorldFoliageRule rule;
	rule.prototype = 2;
	rule.scatter.splatLayer = 1;
	rule.scatter.seed = 4000000000u;
	manifest.foliage.push_back(rule);
	const std::string json = manifest.toJson();
	const WorldManifest read = WorldManifest::parse(json, "test");
	EXPECT_EQ(read.toJson(), json);
	EXPECT_EQ(read.grid.origin, manifest.grid.origin);
	EXPECT_EQ(read.terrain.cells, manifest.terrain.cells);
	EXPECT_EQ(read.foliage[0].scatter.seed, 4000000000u);

	const auto broken = [&json](const std::string& from, const std::string& to) {
		std::string text = json;
		const size_t at = text.find(from);
		EXPECT_NE(at, std::string::npos) << from;
		text.replace(at, from.size(), to);
		return text;
	};
	for (const std::string& text : {std::string("{"), std::string("[]"),
				 broken("bird_world", "other"),
				 broken("\"schema_version\": 2", "\"schema_version\": 9"),
				 broken("\"cellSize\"", "\"size\""), broken("\"cellScale\": 1", "\"cellScale\": 0"),
				 broken("\"splatLayer\": 1", "\"splatLayer\": 4")}) {
		EXPECT_THROW(WorldManifest::parse(text, "test"), std::runtime_error) << text;
	}
}

TEST_F(WorldFiles, FoliageGrowsTheSameEveryTimeAndKeepsPaintedChanges) {
	const WorldManifest world = terrain_splitter::splitToDirectory(
			rollingTerrain(), WorldVector3(1.0e7, 0.0, 0.0), directory, smallTiles());
	WorldFoliageRule sparse;
	sparse.scatter.density = 0.1f;
	sparse.scatter.maxSlopeDegrees = 90.0f;
	WorldFoliageRule dense = sparse;
	dense.prototype = 1;
	dense.scatter.density = 0.4f;
	const FoliageCellLoader loader(directory, TerrainTileSource::open(directory, world),
			{plantPrototype(), plantPrototype(), plantPrototype()}, {sparse, dense}, false);
	const CancellationToken token;
	// Each load goes into a fresh scene, as after a cell was unloaded.
	const auto load = [&](const CellCoord& coord) {
		auto scene = _own_mk<Scene>();
		const auto content = loader.load(coord, token);
		EXPECT_TRUE(content->activate(*scene));
		return scene;
	};
	const auto positions = [](Scene& scene, uint32_t prototype) {
		std::vector<std::pair<uint32_t, float>> out;
		for (const auto& plant : scene.getFoliageSystem()->collectInstances(prototype)) {
			out.emplace_back(plant.id, plant.position.x);
		}
		std::sort(out.begin(), out.end());
		return out;
	};
	auto first = load({1, 0});
	load({0, 0});
	auto second = load({1, 0});
	EXPECT_GT(positions(*first, 0).size(), 50u);
	EXPECT_EQ(positions(*first, 0), positions(*second, 0));
	EXPECT_EQ(positions(*first, 1), positions(*second, 1));
	EXPECT_NE(positions(*first, 0), positions(*load({0, 0}), 0));
	EXPECT_TRUE(loader.difference({1, 0}, *first->getFoliageSystem()).isEmpty());
	EXPECT_FALSE(loader.grows(2));

	// Paint one plant, erase another.
	FoliageSystem& foliage = *first->getFoliageSystem();
	const WorldVector3 painted = world.grid.cellOrigin({1, 0}) + WorldVector3(3.0, 1.0, 4.0);
	const uint32_t paintedId = foliage.addInstance(1, painted, 0.5f, 1.5f);
	EXPECT_GE(paintedId, FoliageOverrides::kFirstPaintedId);
	const uint32_t erased = positions(*first, 1)[5].first;
	EXPECT_TRUE(foliage.removeInstance(1, erased));
	const FoliageOverrides changes = loader.difference({1, 0}, foliage);
	ASSERT_EQ(changes.prototypes.size(), 3u);
	EXPECT_EQ(changes.prototypes[1].removed, std::vector<uint32_t>{erased});
	EXPECT_EQ(changes.prototypes[1].added.size(), 1u);
	EXPECT_TRUE(changes.prototypes[0].removed.empty());

	const std::vector<uint8_t> bytes = changes.toBytes();
	const std::string path =
			WorldManifest::cellPath(directory, {1, 0}, WorldManifest::kFoliageSuffix);
	std::ofstream(path, std::ios::binary)
			.write(reinterpret_cast<const char*>(bytes.data()),
					static_cast<std::streamsize>(bytes.size()));
	EXPECT_EQ(positions(*load({1, 0}), 1), positions(*first, 1));

	for (size_t length = 0; length < bytes.size(); length += 7) {
		EXPECT_THROW(FoliageOverrides::parse({bytes.begin(), bytes.begin() + length}, "cut"),
				std::runtime_error);
	}
	auto trailing = bytes;
	trailing.push_back(0);
	EXPECT_THROW(FoliageOverrides::parse(trailing, "long"), std::runtime_error);
}

namespace {

/** A streamed world without terrain: 100 m cells, objects within 120 m. */
class ObjectWorld : public WorldFiles {
   protected:
	ObjectWorld() {
		WorldManifest manifest;
		manifest.grid.cellSize = 100.0;
		manifest.objects.loadRadius = 120.0f;
		manifest.largeObjects.loadRadius = 500.0f;
		writeManifest(manifest);
		open();
	}

	void open() {
		root = _own_mk<Scene>();
		root->init(nullptr);
		auto component = _own_mk<StreamedWorld>(directory, 0u);
		world = component.get();
		root->addComponent(std::move(component));
	}
	WorldObject* place(const std::string& name, const WorldVector3& position) {
		auto object = _own_mk<WorldObject>();
		object->setName(name);
		object->setWorldPosition(position);
		WorldObject* raw = object.get();
		root->addChild(std::move(object));
		return raw;
	}
	void visit(double x, double z) {
		world->finishLoading({WorldVector3(x, 0.0, z)});
	}
	/** Every live object with a name, in any cell. */
	std::vector<WorldObject*> find(const std::string& name) const {
		return findIn(*root, name);
	}
	static std::vector<WorldObject*> findIn(Scene& scene, const std::string& name) {
		std::vector<WorldObject*> found;
		for (auto& child : scene.getChildren()) {
			if (child->getName() == name) found.push_back(child.get());
			if (auto* inner = dynamic_cast<Scene*>(child.get())) {
				const auto more = findIn(*inner, name);
				found.insert(found.end(), more.begin(), more.end());
			}
		}
		return found;
	}

	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	_own<Scene> root;
	StreamedWorld* world = nullptr;
};

}  // namespace

TEST_F(ObjectWorld, ObjectsComeAndGoWithTheirCells) {
	WorldObject* lamp = place("lamp", {50.0, 2.0, 50.0});
	lamp->setStatic(true);
	lamp->setVisible(false);
	const UUID id = lamp->getUUID();
	auto wall = _own_mk<WorldObject>();
	wall->setName("wall");
	wall->setWorldPosition(WorldVector3(250.0, 0.0, 50.0));
	wall->addComponent(_own_mk<MeshComponent>(std::shared_ptr<Mesh>(createMeshFromArrays(
			{0, 0, 0, 40, 0, 0, 0, 5, 0}, {0, 1, 2}, std::make_shared<Material>()))));
	WorldObject* wallObject = wall.get();
	root->addChild(std::move(wall));
	world->streamObjects({lamp, wallObject});
	EXPECT_TRUE(find("lamp").empty());	// no cell is loaded yet
	EXPECT_EQ(world->getManifest().objects.cells.size(), 1u);
	EXPECT_EQ(world->getManifest().largeObjects.cells.size(), 1u);

	open();	 // as after a restart
	visit(50.0, 50.0);
	ASSERT_EQ(find("lamp").size(), 1u);
	EXPECT_EQ(find("lamp")[0]->getUUID(), id);
	EXPECT_TRUE(find("lamp")[0]->isStatic());
	EXPECT_FALSE(find("lamp")[0]->isVisible());
	EXPECT_EQ(find("wall").size(), 1u);
	const uint64_t unloads = world->getUnloadCount();
	visit(550.0, 50.0);	 // the wall reaches farther than the lamp
	EXPECT_TRUE(find("lamp").empty());
	EXPECT_EQ(find("wall").size(), 1u);
	EXPECT_GT(world->getUnloadCount(), unloads);
	visit(5000.0, 50.0);
	EXPECT_TRUE(find("wall").empty());
	visit(50.0, 50.0);
	EXPECT_EQ(find("lamp").size(), 1u);
}

TEST_F(ObjectWorld, MovedObjectsAreSavedWhereTheyAre) {
	WorldObject* crate = place("crate", {50.0, 0.0, 50.0});
	WorldObject* barrel = place("barrel", {350.0, 0.0, 50.0});
	world->streamObjects({crate, barrel});
	visit(50.0, 50.0);
	crate = find("crate").at(0);
	world->markObjectEdited(crate);
	visit(2000.0, 0.0);
	ASSERT_EQ(find("crate").size(), 1u) << "edited cells stay loaded";
	crate->setWorldPosition(WorldVector3(360.0, 0.0, 50.0));
	world->save();

	open();
	visit(50.0, 50.0);
	EXPECT_TRUE(find("crate").empty());
	visit(350.0, 50.0);
	EXPECT_EQ(find("crate").size(), 1u);
	EXPECT_EQ(find("barrel").size(), 1u) << "an unloaded cell keeps its other objects";
	EXPECT_FALSE(
			fs::exists(WorldManifest::cellPath(directory, {0, 0}, WorldManifest::kObjectsSuffix)));
}

TEST_F(ObjectWorld, WanderersChangeCellsWithoutDuplicates) {
	auto ball = _own_mk<WorldObject>();
	ball->setName("ball");
	ball->setWorldPosition(WorldVector3(50.0, 0.0, 50.0));
	RigidBodySettings settings;
	settings.gravityFactor = 0.0f;
	settings.friction = 0.25f;
	ball->addComponent(_own_mk<RigidBodyComponent>(CollisionShape::capsule(0.5f, 0.25f), settings));
	WorldObject* raw = ball.get();
	root->addChild(std::move(ball));
	world->streamObjects({raw, place("neighbor", {250.0, 0.0, 50.0})});
	visit(150.0, 50.0);
	ASSERT_EQ(find("ball").size(), 1u);
	raw = find("ball")[0];
	const auto body = [&] {
		auto* found = componentOf<RigidBodyComponent>(*find("ball").at(0));
		if (found == nullptr) throw std::runtime_error("the ball lost its body");
		return found;
	};
	EXPECT_FLOAT_EQ(body()->getSettings().friction, 0.25f);
	EXPECT_EQ(body()->getShape().getDimensions(), Vector3(0.5f, 0.25f, 0.0f));

	raw->setWorldPosition(WorldVector3(240.0, 0.0, 50.0));
	body()->setLinearVelocity(Vector3(3.0f, 0.0f, 0.0f));
	visit(300.0, 50.0);	 // its first cell unloads, the one it is in stays
	ASSERT_EQ(find("ball").size(), 1u);
	EXPECT_EQ(find("ball")[0], raw);
	EXPECT_NEAR(body()->getLinearVelocity().x, 3.0f, 1e-3f);
	visit(150.0, 50.0);
	EXPECT_EQ(find("ball").size(), 1u) << "its file must not bring a second one";

	// In a cell without a file, near the viewer: it stays, with the root scene.
	raw->setWorldPosition(WorldVector3(480.0, 0.0, 50.0));
	visit(470.0, 50.0);
	ASSERT_EQ(find("ball").size(), 1u);
	EXPECT_EQ(find("ball")[0]->getParent(), root.get());
}

TEST_F(ObjectWorld, DamagedObjectsAreSkippedAndDamagedFilesFail) {
	world->streamObjects({place("good", {50.0, 0.0, 50.0}), place("bad", {51.0, 0.0, 50.0})});
	const std::string path =
			WorldManifest::cellPath(directory, {0, 0}, WorldManifest::kObjectsSuffix);
	JsonValue objects = ObjectCellLoader::readObjects(path);
	ASSERT_EQ(objects.size(), 2u);
	objects.asArray()[1].set("prefab_asset_id", "00000000-0000-0000-0000-000000000001");
	std::ofstream(path) << ObjectCellLoader::writeObjects(objects);
	visit(50.0, 50.0);
	EXPECT_EQ(find("good").size(), 1u);
	EXPECT_TRUE(find("bad").empty());

	std::ofstream(path) << "{\"format\": \"bird_scene\"";
	open();
	visit(50.0, 50.0);
	EXPECT_EQ(world->getStats().failed, 1u);
	EXPECT_THROW(world->streamObject(place("new", {52.0, 0.0, 50.0})), std::runtime_error);
	EXPECT_EQ(find("new").size(), 1u) << "a failed save must not lose the object";
	EXPECT_THROW(world->streamObject(nullptr), std::invalid_argument);
	EXPECT_THROW(StreamedWorld(directory + "/missing", 0u), std::runtime_error);
}

TEST_F(ObjectWorld, TheRootSceneSavesTheWorldByReference) {
	place("player", {0.0, 1.0, 0.0});
	world->streamObject(place("tree", {50.0, 0.0, 50.0}));
	visit(50.0, 50.0);
	const std::string scene = directory + "/main.scene.bird";
	ASSERT_TRUE(SceneSerializer::saveSceneToFile(root.get(), scene));
	std::string error;
	auto loaded = SceneSerializer::loadSceneFromFile(scene, &error);
	ASSERT_NE(loaded, nullptr) << error;
	EXPECT_EQ(findIn(*loaded, "player").size(), 1u);
	EXPECT_TRUE(findIn(*loaded, "tree").empty());
	EXPECT_NE(componentOf<StreamedWorld>(*loaded), nullptr);
}

TEST(SerializedComponents, EffectsAndBodiesSurviveAScene) {
	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	Scene scene;
	auto object = _own_mk<WorldObject>();
	auto emitter = _own_mk<ParticleEmitter>(64);
	emitter->setSpawnRate(12.0f);
	emitter->setLifetimeRange(1.0f, 2.5f);
	emitter->setBlendMode(ParticleBlendMode::Additive);
	emitter->addBurst(0.5f, 7);
	emitter->setSizeRange(0.25f, 2.0f);
	object->addComponent(std::move(emitter));
	auto character = _own_mk<CharacterControllerComponent>(CharacterSettings{});
	object->addComponent(std::move(character));
	// A hull built from loose points cannot be described by a scene file.
	object->addComponent(_own_mk<RigidBodyComponent>(CollisionShape::convexHull(
			std::vector<Vector3>{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}})));
	scene.addChild(std::move(object));

	std::string error;
	const std::string json = SceneSerializer::serializeSceneToJson(&scene);
	auto loaded = SceneSerializer::deserializeSceneFromJson(json, &error);
	ASSERT_NE(loaded, nullptr) << error;
	WorldObject& copy = *loaded->getChildren().at(0);
	auto* restored = componentOf<ParticleEmitter>(copy);
	ASSERT_NE(restored, nullptr);
	EXPECT_EQ(restored->getCapacity(), 64u);
	EXPECT_FLOAT_EQ(restored->getMaxLifetime(), 2.5f);
	EXPECT_EQ(restored->getBlendMode(), ParticleBlendMode::Additive);
	ASSERT_EQ(restored->getBursts().size(), 1u);
	EXPECT_EQ(restored->getBursts()[0].maxCount, 7u);
	EXPECT_FLOAT_EQ(restored->getSizeOverLife().sample(1.0f), 2.0f);
	EXPECT_NE(componentOf<CharacterControllerComponent>(copy), nullptr);
	EXPECT_EQ(componentOf<RigidBodyComponent>(copy), nullptr);
}
