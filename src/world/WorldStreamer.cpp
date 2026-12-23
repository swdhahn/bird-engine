#include "WorldStreamer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <thread>

#include "../Application.h"
#include "../diagnostics/Logger.h"
#include "../diagnostics/Profiler.h"
#include "../platform/Clock.h"
#include "../scene/Camera.h"
#include "../scene/Scene.h"
#include "../util/ResourceManager.h"
#include "StreamingSource.h"

namespace bird {

namespace {

std::vector<WorldStreamer*>& registry() {
	static std::vector<WorldStreamer*> streamers;
	return streamers;
}

/** Positions of the sources, or of the camera when there are none. */
std::vector<WorldVector3> currentSources() {
	std::vector<WorldVector3> positions;
	for (StreamingSource* source : StreamingSource::all()) {
		positions.push_back(source->world_object()->getWorldPosition());
	}
	if (positions.empty() && APPLICATION != nullptr) {
		if (Camera* camera = APPLICATION->getCamera()) {
			positions.push_back(camera->getWorldPosition());
		}
	}
	return positions;
}

double nearestDistance(
		const WorldGrid& grid, const CellCoord& coord, const std::vector<WorldVector3>& sources) {
	double nearest = std::numeric_limits<double>::max();
	for (const WorldVector3& source : sources) {
		nearest = std::min(nearest, grid.distanceTo(coord, source));
	}
	return nearest;
}

}  // namespace

WorldStreamer::WorldStreamer() : WorldStreamer(JobSystem::defaultWorkerCount()) {}

WorldStreamer::WorldStreamer(uint32_t workerThreads) : m_jobs(workerThreads) {}

WorldStreamer::~WorldStreamer() {
	auto& streamers = registry();
	streamers.erase(std::remove(streamers.begin(), streamers.end(), this), streamers.end());
}

void WorldStreamer::init() {
	if (owner() == nullptr) {
		throw std::logic_error("WorldStreamer: attach it to a Scene object");
	}
	registry().push_back(this);
}

void WorldStreamer::deinit() {
	auto& streamers = registry();
	streamers.erase(std::remove(streamers.begin(), streamers.end(), this), streamers.end());
	for (auto& layer : m_layers) {
		for (auto& [coord, cell] : layer->cells) unload(cell);
		layer->cells.clear();
		layer->searched.clear();
	}
}

Scene* WorldStreamer::owner() {
	return dynamic_cast<Scene*>(world_object());
}

uint32_t WorldStreamer::addLayer(
		const StreamingLayerSettings& settings, std::unique_ptr<CellLoader> loader) {
	if (!loader) throw std::invalid_argument("WorldStreamer::addLayer: loader is null");
	const auto valid = [](double value) { return value > 0.0 && std::isfinite(value); };
	if (!valid(settings.grid.cellSize) || !valid(settings.loadRadius)) {
		throw std::invalid_argument(
				"WorldStreamer::addLayer: cell size and load radius must be positive");
	}
	auto layer = std::make_unique<Layer>();
	layer->settings = settings;
	if (settings.unloadRadius == 0.0f) {
		layer->settings.unloadRadius = settings.loadRadius * 1.25f;
	} else if (!(settings.unloadRadius >= settings.loadRadius)) {
		throw std::invalid_argument(
				"WorldStreamer::addLayer: the unload radius must reach the load radius");
	}
	layer->loader = std::move(loader);
	m_layers.push_back(std::move(layer));
	return static_cast<uint32_t>(m_layers.size() - 1);
}

void WorldStreamer::setBudgetMilliseconds(float milliseconds) {
	if (!(milliseconds > 0.0f)) {
		throw std::invalid_argument("WorldStreamer::setBudgetMilliseconds: must be positive");
	}
	m_budgetMs = milliseconds;
}

void WorldStreamer::update(const std::vector<WorldVector3>& sources) {
	if (sources.empty() || owner() == nullptr) return;
	PROFILE_SCOPE("WorldStreaming");
	const double deadline = platform::now() + m_budgetMs * 0.001;
	for (auto& layer : m_layers) {
		layer->loader->beginUpdate(sources.front());
		requestCells(*layer, sources);
		for (auto& [coord, cell] : layer->cells) {
			cell.distance = layer->pinned.count(coord) != 0
									? 0.0
									: nearestDistance(layer->settings.grid, coord, sources);
		}
	}
	unloadCells(deadline);
	collectResults();
	startJobs();
	if (m_jobs.getWorkerCount() == 0) m_jobs.runOne();
	activateCells(deadline);
	for (auto& layer : m_layers) layer->loader->update(sources.front());
}

void WorldStreamer::requestCells(Layer& layer, const std::vector<WorldVector3>& sources) {
	const WorldGrid& grid = layer.settings.grid;
	// The wanted set changes slowly: search again after a sixteenth of a cell.
	const double tolerance = grid.cellSize / 16.0;
	bool moved = sources.size() != layer.searched.size();
	for (size_t i = 0; !moved && i < sources.size(); i++) {
		moved = glm::length(sources[i] - layer.searched[i]) > tolerance;
	}
	if (!moved) return;
	layer.searched = sources;
	const auto request = [&layer](const CellCoord& coord) {
		if (layer.loader->hasCell(coord)) layer.cells.try_emplace(coord);
	};
	for (const CellCoord& coord : layer.pinned) request(coord);
	const double radius = layer.settings.loadRadius;
	const WorldVector3 reach(radius, 0.0, radius);
	for (const WorldVector3& source : sources) {
		const CellCoord low = grid.cellAt(source - reach);
		const CellCoord high = grid.cellAt(source + reach);
		for (int32_t z = low.z; z <= high.z; z++) {
			for (int32_t x = low.x; x <= high.x; x++) {
				if (grid.distanceTo({x, z}, source) <= radius) request({x, z});
			}
		}
	}
}

void WorldStreamer::startJobs() {
	size_t running = 0;
	struct Waiting {
		Layer* layer;
		CellCoord coord;
		Cell* cell;
	};
	std::vector<Waiting> waiting;
	for (auto& layer : m_layers) {
		for (auto& [coord, cell] : layer->cells) {
			if (cell.state == CellState::Loading) running++;
			if (cell.state == CellState::Queued) waiting.push_back({layer.get(), coord, &cell});
		}
	}
	// Few jobs wait inside the job system, so the nearest cells are chosen
	// again every frame as the sources move.
	const size_t limit = std::max<size_t>(m_jobs.getWorkerCount(), 1) * 2;
	if (running >= limit || waiting.empty()) return;
	const size_t count = std::min(limit - running, waiting.size());
	std::partial_sort(waiting.begin(), waiting.begin() + static_cast<ptrdiff_t>(count),
			waiting.end(),
			[](const Waiting& a, const Waiting& b) { return a.cell->distance < b.cell->distance; });
	for (size_t i = 0; i < count; i++) {
		Cell& cell = *waiting[i].cell;
		cell.state = CellState::Loading;
		cell.pending =
				m_jobs.submit([loader = waiting[i].layer->loader.get(), coord = waiting[i].coord,
									  token = cell.token]() -> std::unique_ptr<CellContent> {
					if (token.isCancelled()) return nullptr;
					return loader->load(coord, token);
				});
	}
}

void WorldStreamer::collectResults() {
	for (auto& layer : m_layers) {
		for (auto& [coord, cell] : layer->cells) {
			if (cell.state != CellState::Loading ||
					cell.pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
				continue;
			}
			try {
				cell.content = cell.pending.get();
				if (!cell.content) throw std::runtime_error("the loader returned nothing");
				cell.state = CellState::Activating;
			} catch (const std::exception& error) {
				fail(*layer, coord, cell, error.what());
			}
		}
	}
}

void WorldStreamer::activateCells(double deadline) {
	do {
		Layer* layer = nullptr;
		CellCoord coord;
		Cell* nearest = nullptr;
		for (auto& candidateLayer : m_layers) {
			for (auto& [candidate, cell] : candidateLayer->cells) {
				if (cell.state != CellState::Activating) continue;
				if (nearest != nullptr && nearest->distance <= cell.distance) continue;
				layer = candidateLayer.get();
				coord = candidate;
				nearest = &cell;
			}
		}
		if (nearest == nullptr) return;
		try {
			if (nearest->scene == nullptr) {
				auto scene = _own_mk<Scene>();
				scene->setName(layer->settings.name + " " + std::to_string(coord.x) + "," +
							   std::to_string(coord.z));
				scene->setEphemeral(true);
				scene->setWorldPosition(layer->settings.grid.cellOrigin(coord));
				nearest->scene = scene.get();
				owner()->addChild(std::move(scene));
			}
			bool done = false;
			while (!done) {
				done = nearest->content->activate(*nearest->scene);
				if (platform::now() >= deadline) break;
			}
			if (done) nearest->state = CellState::Active;
		} catch (const std::exception& error) {
			unload(*nearest);
			fail(*layer, coord, *nearest, error.what());
		}
	} while (platform::now() < deadline);
}

void WorldStreamer::unloadCells(double deadline) {
	bool outOfTime = false;
	for (auto& layer : m_layers) {
		for (auto it = layer->cells.begin(); it != layer->cells.end();) {
			Cell& cell = it->second;
			if (cell.distance <= layer->settings.unloadRadius) {
				++it;
				continue;
			}
			// Cells without a scene cost nothing to drop.
			if (cell.scene != nullptr) {
				if (outOfTime) {
					++it;
					continue;
				}
				m_unloadedSinceSweep = true;
			}
			unload(cell);
			it = layer->cells.erase(it);
			outOfTime = platform::now() >= deadline;
		}
	}
	// Sweep once everything out of reach is gone, not after each cell.
	if (m_unloadedSinceSweep && !outOfTime && RESOURCE_MANAGER != nullptr) {
		RESOURCE_MANAGER->unloadUnused();
		m_unloadedSinceSweep = false;
	}
}

void WorldStreamer::unload(Cell& cell) {
	cell.token.cancel();
	if (cell.scene != nullptr) {
		cell.content->deactivate(*cell.scene);
		owner()->removeChild(cell.scene);
		cell.scene = nullptr;
		m_unloadCount++;
	}
	cell.content.reset();
}

void WorldStreamer::fail(
		const Layer& layer, const CellCoord& coord, Cell& cell, const char* reason) {
	cell.state = CellState::Failed;
	BIRD_LOG_ERROR("World", "Cannot load " + layer.settings.name + " cell " +
									std::to_string(coord.x) + "," + std::to_string(coord.z) + ": " +
									reason);
}

void WorldStreamer::finishLoading(const std::vector<WorldVector3>& sources) {
	if (sources.empty()) return;
	const float budget = m_budgetMs;
	m_budgetMs = 1000.0f;
	for (;;) {
		update(sources);
		const StreamingStats stats = getStats();
		if (stats.queued + stats.loading + stats.activating == 0) break;
		if (stats.activating == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	m_budgetMs = budget;
}

void WorldStreamer::finishLoading() {
	finishLoading(currentSources());
}

const WorldStreamer::Layer& WorldStreamer::layerAt(uint32_t layer) const {
	if (layer >= m_layers.size()) {
		throw std::out_of_range("WorldStreamer: unknown layer " + std::to_string(layer));
	}
	return *m_layers[layer];
}

CellState WorldStreamer::getCellState(uint32_t layer, int32_t cellX, int32_t cellZ) const {
	const auto& cells = layerAt(layer).cells;
	const auto found = cells.find({cellX, cellZ});
	return found != cells.end() ? found->second.state : CellState::Unloaded;
}

Scene* WorldStreamer::getCellScene(uint32_t layer, int32_t cellX, int32_t cellZ) const {
	const auto& cells = layerAt(layer).cells;
	const auto found = cells.find({cellX, cellZ});
	return found != cells.end() ? found->second.scene : nullptr;
}

void WorldStreamer::setCellPinned(uint32_t layer, int32_t cellX, int32_t cellZ, bool pinned) {
	Layer& target = const_cast<Layer&>(layerAt(layer));
	if (pinned) {
		target.pinned.insert({cellX, cellZ});
	} else {
		target.pinned.erase({cellX, cellZ});
	}
	target.searched.clear();  // search again
}

StreamingStats WorldStreamer::getStats() const {
	StreamingStats stats;
	for (const auto& layer : m_layers) {
		for (const auto& [coord, cell] : layer->cells) {
			switch (cell.state) {
				case CellState::Queued:
					stats.queued++;
					break;
				case CellState::Loading:
					stats.loading++;
					break;
				case CellState::Activating:
					stats.activating++;
					break;
				case CellState::Active:
					stats.active++;
					break;
				case CellState::Failed:
					stats.failed++;
					break;
				case CellState::Unloaded:
					break;
			}
		}
	}
	return stats;
}

void WorldStreamer::_updateAll() {
	if (registry().empty()) return;
	const std::vector<WorldVector3> sources = currentSources();
	// A copy: activated content may add or remove streamers.
	const std::vector<WorldStreamer*> streamers = registry();
	for (WorldStreamer* streamer : streamers) {
		const auto& live = registry();
		if (std::find(live.begin(), live.end(), streamer) != live.end()) streamer->update(sources);
	}
}

}  // namespace bird
