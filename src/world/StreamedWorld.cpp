#include "StreamedWorld.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>

#include "../Application.h"
#include "../foliage/FoliagePackage.h"
#include "../foliage/FoliageSystem.h"
#include "../platform/VFS.h"
#include "../renders/GraphicsPipeline.h"
#include "../renders/generic/Mesh.h"
#include "../scene/Scene.h"
#include "../scene/components/MeshComponent.h"
#include "../serialization/JsonArchive.h"
#include "../serialization/PrefabManager.h"
#include "../serialization/SceneSerializer.h"
#include "../terrain/HeightField.h"
#include "../terrain/TerrainComponent.h"
#include "../terrain/TerrainGenerator.h"
#include "FoliageCellLoader.h"
#include "GroundColorMap.h"
#include "ObjectCellLoader.h"
#include "TerrainCellLoader.h"
#include "TerrainHorizonMap.h"
#include "TerrainTileSource.h"
#include "WaterCellLoader.h"
#include "WaterWaves.h"

namespace bird {

namespace {

/** Objects at least this wide, as a fraction of a cell, stream from farther away. */
constexpr double kLargeObjectFraction = 0.25;

WorldManifest readManifest(const std::string& directory) {
	const std::string path = directory + "/" + WorldManifest::kFileName;
	const auto bytes = platform::VFS::get().readFile(path);
	if (!bytes) throw std::runtime_error("StreamedWorld: cannot read " + path);
	return WorldManifest::parse(std::string(bytes->begin(), bytes->end()), path);
}

/** Replaces a file whole: readers see the old or the new one, never a part. */
void replaceFile(const std::string& path, const char* data, size_t size) {
	const std::string temporary = path + ".tmp";
	std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
	out.write(data, static_cast<std::streamsize>(size));
	out.close();
	std::error_code error;
	if (out) std::filesystem::rename(temporary, path, error);
	if (!out || error) throw std::runtime_error("StreamedWorld: cannot write " + path);
}

void expandBounds(WorldObject& object, WorldAABB& bounds) {
	const WorldVector3 center = object.getWorldPosition() + object.getLocalPosition();
	bounds.expand(WorldAABB(AABB{Vector3(0.0f), Vector3(0.0f)}, center));
	const Matrix4 model = createTransformMatrix(&object, center);
	for (auto& component : object.getComponents()) {
		auto* meshes = dynamic_cast<MeshComponent*>(component.get());
		if (meshes == nullptr) continue;
		for (const auto& mesh : meshes->getMeshes()) {
			if (!mesh || mesh->getLocalBounds().isEmpty()) continue;
			bounds.expand(WorldAABB(mesh->getLocalBounds().transformed(model), center));
		}
	}
	if (auto* scene = dynamic_cast<Scene*>(&object)) {
		for (auto& child : scene->getChildren()) expandBounds(*child, bounds);
	}
}

}  // namespace

StreamedWorld::StreamedWorld(const std::string& directory)
	: StreamedWorld(directory, JobSystem::defaultWorkerCount()) {}

StreamedWorld::StreamedWorld(const std::string& directory, uint32_t workerThreads)
	: WorldStreamer(workerThreads),
	  m_directory(directory),
	  m_manifest(readManifest(directory)),
	  m_source(TerrainTileSource::open(directory, m_manifest)),
	  m_tiles(std::make_shared<TerrainTileSet>()) {
	addTerrainLayers();
	addWaterLayer();
	addFoliageLayers();
	addObjectLayer("Objects", m_manifest.objects, WorldManifest::kObjectsSuffix);
	addObjectLayer("Large Objects", m_manifest.largeObjects, WorldManifest::kLargeObjectsSuffix);
}

StreamedWorld::~StreamedWorld() = default;

void StreamedWorld::init() {
	WorldStreamer::init();
	if (m_horizons && APPLICATION && APPLICATION->getGraphicsPipeline()) {
		APPLICATION->getGraphicsPipeline()->setTerrainHorizonMap(m_horizons);
	}
	for (ObjectLayer& layer : m_objects) {
		layer.residents->owner = dynamic_cast<Scene*>(world_object());
	}
}

void StreamedWorld::deinit() {
	for (ObjectLayer& layer : m_objects) layer.residents->owner = nullptr;
	if (m_horizons && APPLICATION && APPLICATION->getGraphicsPipeline() &&
		APPLICATION->getGraphicsPipeline()->getTerrainHorizonMap() == m_horizons) {
		APPLICATION->getGraphicsPipeline()->setTerrainHorizonMap(nullptr);
	}
	WorldStreamer::deinit();
}

void StreamedWorld::addTerrainLayers() {
	const TerrainGenerator* generator = m_source->generator();
	if (generator != nullptr && generator->hasGroundColors()) {
		m_groundColors = std::make_shared<GroundColorMap>(*generator, m_manifest.grid,
				std::max(m_manifest.terrain.loadRadius, m_manifest.horizon.loadRadius));
	}
	// Horizons are computed once per cell, by the widest of the first two
	// levels, which loads every cell either does.
	const size_t horizonLevel = std::min<size_t>(1, m_source->levels().size() - 1);
	if (generator != nullptr && !m_source->levels().empty()) {
		m_horizons = std::make_shared<TerrainHorizonMap>(*generator, m_source->grid(horizonLevel),
				m_source->levels()[horizonLevel].loadRadius);
	}
	std::shared_ptr<TerrainTileSet> tiles = m_tiles;
	std::shared_ptr<const TerrainTileSet> finer;
	for (size_t level = 0; level < m_source->levels().size(); level++) {
		StreamingLayerSettings settings;
		settings.name = level == 0	 ? "Terrain"
						: level == 1 ? "Horizon"
									 : "Ring " + std::to_string(level - 1);
		settings.grid = m_source->grid(level);
		settings.loadRadius = m_source->levels()[level].loadRadius;
		// The rings lie too far out for the map, and too far away to tell.
		addLayer(settings, std::make_unique<TerrainCellLoader>(m_source, level, tiles, finer,
								   level <= 1 ? m_groundColors : nullptr,
								   level == horizonLevel ? m_horizons : nullptr));
		finer = std::move(tiles);
		tiles = std::make_shared<TerrainTileSet>();
	}
}

void StreamedWorld::addWaterLayer() {
	const TerrainGenerator* generator = m_source->generator();
	if (generator == nullptr || !generator->hasWater()) return;
	StreamingLayerSettings settings;
	settings.name = "Water";
	settings.grid = m_manifest.grid;
	settings.loadRadius = m_manifest.horizon.loadRadius;
	auto loader = std::make_unique<WaterCellLoader>(
			m_source, m_manifest.grid, m_manifest.terrain.cells);
	m_waterMaterial = loader->material();
	addLayer(settings, std::move(loader));
}

void StreamedWorld::addFoliageLayers() {
	if (m_manifest.foliage.empty()) return;
	const format::FoliageFileData file =
			format::readFoliageFile(m_directory + "/" + WorldManifest::kPaletteName);
	std::vector<std::shared_ptr<FoliagePrototype>> palette;
	for (const format::FoliageFilePrototype& stored : file.prototypes) {
		if (stored.lod0Path.empty()) {
			throw std::runtime_error(
					"StreamedWorld: the foliage palette holds a removed prototype");
		}
		palette.push_back(format::buildPrototype(stored));
	}
	// Grass loads near the viewer and trees from afar: one layer per radius.
	std::map<float, std::vector<WorldFoliageRule>> byRadius;
	for (const WorldFoliageRule& rule : m_manifest.foliage)
		byRadius[rule.loadRadius].push_back(rule);
	for (const auto& [radius, rules] : byRadius) {
		StreamingLayerSettings settings;
		settings.name = "Foliage " + std::to_string(static_cast<int>(radius)) + " m";
		settings.grid = m_manifest.grid;
		settings.loadRadius = radius;
		auto loader = std::make_unique<FoliageCellLoader>(
				m_directory, m_source, palette, rules, m_manifest.trample);
		const FoliageCellLoader* borrowed = loader.get();
		m_foliage.push_back({addLayer(settings, std::move(loader)), borrowed});
	}
}

uint32_t StreamedWorld::growFoliage(const std::vector<_ref<FoliagePrototype>>& prototypes,
		const std::vector<FoliageScatterSettings>& rules, float loadRadius) {
	if (prototypes.empty() || prototypes.size() != rules.size()) {
		throw std::invalid_argument(
				"StreamedWorld::growFoliage: needs one rule for each prototype");
	}
	std::vector<WorldFoliageRule> grown;
	for (uint32_t i = 0; i < rules.size(); i++) grown.push_back({i, loadRadius, rules[i]});
	StreamingLayerSettings settings;
	settings.name = "Grown foliage";
	settings.grid = m_manifest.grid;
	settings.loadRadius = loadRadius;
	// No directory: painted changes belong to the palette's prototypes.
	return addLayer(settings, std::make_unique<FoliageCellLoader>("", m_source, prototypes,
									  std::move(grown), m_manifest.trample));
}

void StreamedWorld::addObjectLayer(
		const char* name, WorldLayerManifest& manifest, const char* suffix) {
	StreamingLayerSettings settings;
	settings.name = name;
	settings.grid = m_manifest.layerGrid(manifest);
	settings.loadRadius = manifest.loadRadius;
	auto residents = std::make_shared<ObjectResidents>(settings.grid, manifest.loadRadius);
	auto loader =
			std::make_unique<ObjectCellLoader>(m_directory, suffix, manifest.cells, residents);
	ObjectCellLoader* borrowed = loader.get();
	const uint32_t index = addLayer(settings, std::move(loader));
	m_objects.push_back({index, borrowed, std::move(residents), &manifest, suffix});
}

TerrainComponent* StreamedWorld::getTerrainAt(const WorldVector3& position) const {
	return m_tiles->find(m_manifest.grid.cellAt(position));
}

double StreamedWorld::getGroundHeight(double worldX, double worldZ) const {
	const TerrainComponent* loaded = getTerrainAt(WorldVector3(worldX, 0.0, worldZ));
	return loaded != nullptr ? loaded->getHeightAt(worldX, worldZ)
							 : m_source->heightAt(worldX, worldZ);
}

int32_t StreamedWorld::getBiome(double worldX, double worldZ) const {
	const TerrainGenerator* generator = m_source->generator();
	return generator != nullptr ? generator->biomeAt({worldX, worldZ}) : -1;
}

double StreamedWorld::getWaterLevel(double worldX, double worldZ) const {
	const TerrainGenerator* generator = m_source->generator();
	if (generator == nullptr || !generator->hasWater()) {
		return -std::numeric_limits<double>::infinity();
	}
	return m_manifest.grid.origin.y + generator->waterSurfaceAt({worldX, worldZ}).level;
}

double StreamedWorld::getWaterSurface(double worldX, double worldZ) const {
	const TerrainGenerator* generator = m_source->generator();
	if (generator == nullptr || !generator->hasWater()) {
		return -std::numeric_limits<double>::infinity();
	}
	const WaterSurface water = generator->waterSurfaceAt({worldX, worldZ});
	const double level = m_manifest.grid.origin.y + water.level;
	if (water.sea <= 0.0f) return level;
	const GraphicsPipeline* pipeline =
		APPLICATION != nullptr ? APPLICATION->getGraphicsPipeline() : nullptr;
	const float depth = static_cast<float>(level - getGroundHeight(worldX, worldZ));
	return level + waveHeight(water, depth, {worldX, worldZ},
							  pipeline != nullptr ? pipeline->getShaderTime() : 0.0);
}

Vector4 StreamedWorld::getRiverPlace(double worldX, double worldZ) const {
	const TerrainGenerator* generator = m_source->generator();
	if (generator == nullptr || !generator->hasWater()) return Vector4(0.0f);
	const WaterSurface water = generator->waterSurfaceAt({worldX, worldZ});
	const RiverPlace& river = water.river;
	return {river.along, river.across, std::atan2(river.heading.y, river.heading.x),
			glm::length(water.current)};
}

ShaderMaterial* StreamedWorld::getWaterMaterial() const {
	return m_waterMaterial.get();
}

_ref<Texture> StreamedWorld::getGroundColorMap(uint32_t layer) const {
	if (layer >= GroundColorMap::kLayers) {
		throw std::out_of_range("StreamedWorld::getGroundColorMap: there are two layers");
	}
	return m_groundColors ? m_groundColors->texture(layer) : nullptr;
}

Vector4 StreamedWorld::getGroundColorPlacement() const {
	return m_groundColors ? m_groundColors->placement() : Vector4(0.0f);
}

std::optional<HeightFieldHit> StreamedWorld::raycastTerrain(
		const WorldVector3& origin, const Vector3& direction, float maxDistance) const {
	std::optional<HeightFieldHit> nearest;
	for (const auto& [coord, terrain] : m_tiles->tiles()) {
		const auto hit =
				terrain->raycast(origin, direction, nearest ? nearest->distance : maxDistance);
		if (hit) nearest = hit;
	}
	return nearest;
}

std::vector<FoliageTile> StreamedWorld::foliageTilesNear(
		const WorldVector3& center, float radius, uint32_t prototype) const {
	std::vector<FoliageTile> found;
	const WorldVector3 reach(radius, 0.0, radius);
	const CellCoord low = m_manifest.grid.cellAt(center - reach);
	const CellCoord high = m_manifest.grid.cellAt(center + reach);
	for (const FoliageLayer& layer : m_foliage) {
		if (!layer.loader->grows(prototype)) continue;
		for (int32_t z = low.z; z <= high.z; z++) {
			for (int32_t x = low.x; x <= high.x; x++) {
				TerrainComponent* terrain = m_tiles->find({x, z});
				if (terrain == nullptr || getCellState(layer.layer, x, z) != CellState::Active) {
					continue;
				}
				FoliageSystem* foliage = getCellScene(layer.layer, x, z)->getFoliageSystem();
				if (foliage != nullptr) found.push_back({terrain, foliage, layer.layer, {x, z}});
			}
		}
		// The editor paints one layer: the first that grows the prototype.
		break;
	}
	return found;
}

void StreamedWorld::markFoliageEdited(const FoliageTile& tile) {
	if (m_editedFoliage.insert({tile.layer, {tile.cell.x, tile.cell.z}}).second) {
		setCellPinned(tile.layer, tile.cell.x, tile.cell.z, true);
	}
}

void StreamedWorld::markObjectEdited(WorldObject* object) {
	for (Scene* parent = object != nullptr ? object->getParent() : nullptr; parent != nullptr;
			parent = parent->getParent()) {
		for (const ObjectLayer& layer : m_objects) {
			for (const auto& [coord, scene] : layer.residents->scenes) {
				if (scene != parent) continue;
				if (m_editedObjects.insert({layer.layer, {coord.x, coord.z}}).second) {
					setCellPinned(layer.layer, coord.x, coord.z, true);
				}
				return;
			}
		}
	}
}

void StreamedWorld::save() {
	saveFoliage();
	saveObjects({});
}

void StreamedWorld::saveFoliage() {
	if (m_editedFoliage.empty()) return;
	std::filesystem::create_directories(m_directory + "/cells");
	for (const auto& [layerIndex, cell] : m_editedFoliage) {
		const CellCoord coord{cell.first, cell.second};
		Scene* scene = getCellScene(layerIndex, coord.x, coord.z);
		const auto layer = std::find_if(m_foliage.begin(), m_foliage.end(),
				[index = layerIndex](
						const FoliageLayer& candidate) { return candidate.layer == index; });
		if (scene == nullptr || scene->getFoliageSystem() == nullptr) continue;
		FoliageOverrides changes = layer->loader->difference(coord, *scene->getFoliageSystem());
		const std::string path =
				WorldManifest::cellPath(m_directory, coord, WorldManifest::kFoliageSuffix);
		// The file also holds the changes of prototypes other layers grow.
		if (const auto bytes = platform::VFS::get().readFile(path)) {
			FoliageOverrides stored = FoliageOverrides::parse(*bytes, path);
			for (uint32_t id = 0; id < stored.prototypes.size() && id < changes.prototypes.size();
					id++) {
				if (!layer->loader->grows(id))
					changes.prototypes[id] = std::move(stored.prototypes[id]);
			}
		}
		if (changes.isEmpty()) {
			std::error_code ignored;
			std::filesystem::remove(path, ignored);
		} else {
			const std::vector<uint8_t> bytes = changes.toBytes();
			replaceFile(path, reinterpret_cast<const char*>(bytes.data()), bytes.size());
		}
	}
	for (const auto& [layer, cell] : m_editedFoliage) {
		setCellPinned(layer, cell.first, cell.second, false);
	}
	m_editedFoliage.clear();
}

const StreamedWorld::ObjectLayer& StreamedWorld::layerFor(WorldObject& object) const {
	WorldAABB bounds;
	expandBounds(object, bounds);
	const WorldVector3 size = bounds.max - bounds.min;
	const bool large = std::max(size.x, size.z) >= m_manifest.grid.cellSize * kLargeObjectFraction;
	return m_objects[large ? 1 : 0];
}

void StreamedWorld::saveObjects(const std::vector<WorldObject*>& added) {
	// Half-loaded cells would lose the objects still to come.
	finishLoading();

	using Target = std::pair<const ObjectLayer*, std::pair<int32_t, int32_t>>;
	std::map<Target, JsonValue> files;
	std::vector<WorldObject*> objects = added;
	for (const ObjectLayer& layer : m_objects) {
		for (const auto& [coord, scene] : layer.residents->scenes) {
			if (getCellState(layer.layer, coord.x, coord.z) != CellState::Active) continue;
			// Rewritten from what is loaded, even when nothing is left in it.
			files.emplace(Target{&layer, {coord.x, coord.z}}, JsonValue::array());
			for (auto& child : scene->getChildren()) {
				if (!child->isEphemeral()) objects.push_back(child.get());
			}
		}
	}

	SerializationContext context;
	context.prefabManager = PrefabManager::get();
	context.assetDirectory = m_directory + "/cells";
	for (WorldObject* object : objects) {
		const ObjectLayer& layer = layerFor(*object);
		const CellCoord coord = layer.residents->grid.cellAt(object->getWorldPosition());
		const Target target{&layer, {coord.x, coord.z}};
		auto file = files.find(target);
		if (file == files.end()) {
			// Not loaded: add to what the file holds.
			JsonValue stored = layer.manifest->cells.count(coord) != 0
									   ? ObjectCellLoader::readObjects(WorldManifest::cellPath(
												 m_directory, coord, layer.suffix))
									   : JsonValue::array();
			file = files.emplace(target, std::move(stored)).first;
		}
		JsonWriteArchive archive;
		archive.setContext(&context);
		SceneSerializer::serializeEntity(*object, archive);
		JsonValue::Array& list = file->second.asArray();
		const std::string id = object->getUUIDString();
		list.erase(std::remove_if(list.begin(), list.end(),
						   [&id](const JsonValue& entry) {
							   const JsonValue* uuid = entry.find("uuid");
							   return uuid != nullptr && uuid->isString() && uuid->asString() == id;
						   }),
				list.end());
		list.push_back(std::move(archive.root()));
	}

	std::filesystem::create_directories(m_directory + "/cells");
	std::vector<std::string> emptied;
	for (auto& [target, list] : files) {
		const CellCoord coord{target.second.first, target.second.second};
		const std::string path = WorldManifest::cellPath(m_directory, coord, target.first->suffix);
		if (list.size() == 0) {
			if (target.first->manifest->cells.erase(coord) != 0) emptied.push_back(path);
			continue;
		}
		const std::string text = ObjectCellLoader::writeObjects(std::move(list));
		replaceFile(path, text.data(), text.size());
		target.first->manifest->cells.insert(coord);
	}
	const std::string manifest = m_manifest.toJson();
	replaceFile(m_directory + "/" + WorldManifest::kFileName, manifest.data(), manifest.size());
	for (const std::string& path : emptied) {
		std::error_code ignored;
		std::filesystem::remove(path, ignored);
	}
	for (const ObjectLayer& layer : m_objects) layer.loader->setCells(layer.manifest->cells);
	for (const auto& [layer, cell] : m_editedObjects) {
		setCellPinned(layer, cell.first, cell.second, false);
	}
	m_editedObjects.clear();
}

void StreamedWorld::streamObject(WorldObject* object) {
	streamObjects({object});
}

void StreamedWorld::streamObjects(const std::vector<WorldObject*>& objects) {
	auto* owner = dynamic_cast<Scene*>(world_object());
	for (WorldObject* object : objects) {
		if (owner == nullptr || object == nullptr || object->getParent() != owner ||
				object->isEphemeral()) {
			throw std::invalid_argument(
					"StreamedWorld::streamObjects: needs persistent children of the owner scene");
		}
	}
	saveObjects(objects);
	for (WorldObject* object : objects) {
		const ObjectLayer& layer = layerFor(*object);
		const auto& scenes = layer.residents->scenes;
		const auto host = scenes.find(layer.residents->grid.cellAt(object->getWorldPosition()));
		if (host != scenes.end()) {
			layer.residents->remember(*object);
			host->second->addChild(owner->detachChild(object));
		} else {
			// Streams back in from its file when a source comes near.
			owner->removeChild(object);
		}
	}
}

}  // namespace bird
