#include "FoliageCellLoader.h"

#include <algorithm>
#include <stdexcept>
#include <unordered_set>

#include "../foliage/FoliagePrototype.h"
#include "../foliage/FoliageScatter.h"
#include "../foliage/FoliageSystem.h"
#include "../platform/VFS.h"
#include "../scene/Scene.h"
#include "../terrain/HeightField.h"
#include "../terrain/TerrainGenerator.h"
#include "../terrain/TerrainSplatMap.h"
#include "TerrainTileSource.h"

namespace bird {

namespace {

/** Ids reserved for the scatter grid of each rule; 64 rules stay below 2^30. */
constexpr uint32_t kIdsPerRule = 1u << 24;

uint32_t mixBits(uint32_t h) {
	h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
	h = (h ^ (h >> 12)) * 0x297A2D39u;
	return h ^ (h >> 15);
}

/** Decorrelates cells that share a rule. */
uint32_t cellSeed(uint32_t seed, const CellCoord& coord) {
	return mixBits(seed ^ static_cast<uint32_t>(coord.x) * 0x9E3779B1u ^
				   static_cast<uint32_t>(coord.z) * 0x85EBCA77u);
}

class FoliageContent : public CellContent {
   public:
	explicit FoliageContent(_own<FoliageSystem> system) : m_system(std::move(system)) {}
	bool activate(Scene& cell) override {
		cell.addComponent(std::move(m_system));
		return true;
	}

   private:
	_own<FoliageSystem> m_system;
};

}  // namespace

FoliageCellLoader::FoliageCellLoader(std::string directory,
		std::shared_ptr<const TerrainTileSource> source,
		std::vector<std::shared_ptr<FoliagePrototype>> palette, std::vector<WorldFoliageRule> rules,
		bool trample)
	: m_directory(std::move(directory)),
	  m_source(std::move(source)),
	  m_palette(std::move(palette)),
	  m_rules(std::move(rules)),
	  m_trample(trample) {
	for (const WorldFoliageRule& rule : m_rules) {
		if (rule.prototype >= m_palette.size() || !m_palette[rule.prototype]) {
			throw std::invalid_argument("FoliageCellLoader: a rule names prototype " +
										std::to_string(rule.prototype) +
										", which the palette lacks");
		}
	}
}

bool FoliageCellLoader::hasCell(const CellCoord& coord) const {
	return m_source->hasCell(0, coord);
}

bool FoliageCellLoader::grows(uint32_t prototype) const {
	return std::any_of(m_rules.begin(), m_rules.end(),
			[prototype](const WorldFoliageRule& rule) { return rule.prototype == prototype; });
}

void FoliageCellLoader::thin(std::vector<FoliageInstance>& plants, const HeightField& ground,
		uint32_t prototype, const CellCoord& coord, uint32_t seed) const {
	const TerrainGenerator& generator = *m_source->generator();
	const WorldVector3 corner = m_source->grid(0).cellOrigin(coord);
	const auto dropped = [&](const FoliageInstance& plant) {
		TerrainSurfacePoint point;
		point.position = WorldVector2(corner.x + plant.position.x, corner.z + plant.position.z);
		point.height = plant.position.y;
		point.normal = ground.getNormalAt(plant.position.x, plant.position.z);
		const float draw = static_cast<float>(mixBits(plant.id ^ seed) >> 8) / 16777216.0f;
		return !(draw < generator.foliageDensity(prototype, point));
	};
	plants.erase(std::remove_if(plants.begin(), plants.end(), dropped), plants.end());
}

std::vector<std::vector<FoliageInstance>> FoliageCellLoader::grow(const CellCoord& coord) const {
	const std::shared_ptr<const TerrainTile> tile = m_source->tile(0, coord);
	const std::shared_ptr<const HeightField>& heights = tile->heights;
	TerrainSplatMap splat(tile->look.splatWidth, tile->look.splatHeight);
	splat.replacePixels(tile->look.splat);
	std::vector<std::vector<FoliageInstance>> grown(m_palette.size());
	for (size_t i = 0; i < m_rules.size(); i++) {
		FoliageScatterSettings settings = m_rules[i].scatter;
		if (settings.density * heights->getSizeX() * heights->getSizeZ() >
				0.99f * static_cast<float>(kIdsPerRule)) {
			throw std::runtime_error("FoliageCellLoader: a rule is too dense for the cell size");
		}
		settings.seed = cellSeed(settings.seed, coord);
		std::vector<FoliageInstance> placed = foliage::scatter(
				*heights, splat, Vector3(0.0f), settings, static_cast<uint32_t>(i) * kIdsPerRule);
		// The generator knows nothing of the ground in terrain files.
		if (!tile->authored) {
			thin(placed, *heights, m_rules[i].prototype, coord, settings.seed);
		}
		std::vector<FoliageInstance>& target = grown[m_rules[i].prototype];
		target.insert(target.end(), placed.begin(), placed.end());
	}
	return grown;
}

std::unique_ptr<CellContent> FoliageCellLoader::load(
		const CellCoord& coord, const CancellationToken& token) const {
	std::vector<std::vector<FoliageInstance>> grown = grow(coord);
	if (token.isCancelled()) return nullptr;
	const std::string path =
			WorldManifest::cellPath(m_directory, coord, WorldManifest::kFoliageSuffix);
	FoliageOverrides overrides;
	if (!m_directory.empty() && platform::VFS::get().exists(path)) {
		const auto bytes = platform::VFS::get().readFile(path);
		if (!bytes) throw std::runtime_error("FoliageCellLoader: cannot read " + path);
		overrides = FoliageOverrides::parse(*bytes, path);
	}
	// A system without an owner touches neither the scene nor the renderer.
	auto system = _own_mk<FoliageSystem>();
	system->setOrigin(m_source->grid(0).cellOrigin(coord));
	system->setTrampleEnabled(m_trample);
	for (uint32_t id = 0; id < m_palette.size(); id++) {
		// Every system has every slot, so ids equal palette indices.
		system->addPrototype(m_palette[id]);
		if (!grows(id)) continue;
		std::vector<FoliageInstance>& instances = grown[id];
		if (id < overrides.prototypes.size()) {
			const FoliageOverrides::Prototype& changes = overrides.prototypes[id];
			instances.erase(std::remove_if(instances.begin(), instances.end(),
									[&changes](const FoliageInstance& instance) {
										return std::binary_search(changes.removed.begin(),
												changes.removed.end(), instance.id);
									}),
					instances.end());
			instances.insert(instances.end(), changes.added.begin(), changes.added.end());
		}
		system->insertInstances(id, instances);
		system->reserveIds(id, FoliageOverrides::kFirstPaintedId);
		system->gpuCapacity(id);  // lays out the GPU records here, not on the main thread
	}
	return std::make_unique<FoliageContent>(std::move(system));
}

FoliageOverrides FoliageCellLoader::difference(
		const CellCoord& coord, const FoliageSystem& current) const {
	const std::vector<std::vector<FoliageInstance>> grown = grow(coord);
	FoliageOverrides result;
	result.prototypes.resize(grown.size());
	for (uint32_t id = 0; id < grown.size(); id++) {
		if (!grows(id)) continue;
		FoliageOverrides::Prototype& changes = result.prototypes[id];
		std::unordered_set<uint32_t> present;
		for (const FoliageInstance& instance : current.collectInstances(id)) {
			present.insert(instance.id);
			if (instance.id >= FoliageOverrides::kFirstPaintedId) changes.added.push_back(instance);
		}
		for (const FoliageInstance& instance : grown[id]) {
			if (present.count(instance.id) == 0) changes.removed.push_back(instance.id);
		}
		std::sort(changes.removed.begin(), changes.removed.end());
		std::sort(changes.added.begin(), changes.added.end(),
				[](const FoliageInstance& a, const FoliageInstance& b) { return a.id < b.id; });
	}
	return result;
}

}  // namespace bird
