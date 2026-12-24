#include "RiverNetwork.h"

#include <algorithm>
#include <cmath>

namespace bird {

namespace {

/** Below this continent value a corner is at sea even where a headland juts out. */
constexpr float kOpenSea = -0.06f;
/** Straight pieces to a stretch between two corners. */
constexpr int kPieces = 32;

float halfWidthOf(uint32_t flow) {
	return flow == 0 ? 1.0f : std::min(3.0f + 2.0f * std::sqrt(static_cast<float>(flow)), 18.0f);
}

}  // namespace

float WaterPiece::along(const WorldVector2& position) const {
	const WorldVector2 run = to - from;
	const double length = glm::dot(run, run);
	if (length <= 0.0) return 0.0f;
	return static_cast<float>(std::clamp(glm::dot(position - from, run) / length, 0.0, 1.0));
}

float WaterPiece::gapTo(const WorldVector2& position) const {
	const float t = along(position);
	const WorldVector2 offset = position - glm::mix(from, to, static_cast<double>(t));
	float halfWidth = glm::mix(fromHalfWidth, toHalfWidth, t);
	if (from == to) {
		// Bays all around the lake, different for each one.
		const double angle = std::atan2(offset.y, offset.x);
		const double wave = 0.5 * std::sin(2.0 * angle + from.x) +
							0.3 * std::sin(3.0 * angle + from.y) +
							0.2 * std::sin(5.0 * angle + from.x + from.y);
		halfWidth *= static_cast<float>(0.72 + 0.28 * wave);
	}
	return static_cast<float>(glm::length(offset)) - halfWidth;
}

const RiverCorner& RiverNetwork::cornerLocked(const CornerId& id) const {
	const auto found = m_corners.find(id);
	if (found != m_corners.end()) return found->second;
	const auto continentAt = [this](const CornerId& corner) {
		return m_map.continent(m_map.toWorld(m_map.corner(corner)));
	};
	RiverCorner corner;
	corner.position = m_map.toWorld(m_map.corner(id));
	corner.continent = m_map.continent(corner.position);
	corner.level = std::max(RegionMap::heightOf(corner.continent), 0.0f);
	corner.sea = corner.continent < kOpenSea;
	if (!corner.sea) {
		float lowest = corner.continent;
		for (const CornerId& neighbor : RegionMap::neighborsOf(id)) {
			const float continent = continentAt(neighbor);
			if (continent >= lowest) continue;
			lowest = continent;
			corner.downstream = neighbor;
		}
	}
	return m_corners.emplace(id, corner).first->second;
}

uint32_t RiverNetwork::inflowLocked(const CornerId& id) const {
	uint32_t total = 0;
	for (const CornerId& neighbor : RegionMap::neighborsOf(id)) {
		if (cornerLocked(neighbor).downstream == id) total += flowLocked(neighbor);
	}
	return total;
}

uint32_t RiverNetwork::flowLocked(const CornerId& id) const {
	const auto found = m_flows.find(id);
	if (found != m_flows.end()) return found->second;
	uint32_t flow = 0;
	if (cornerLocked(id).downstream) {
		// Upstream corners lie ever higher, so this ends at the watershed.
		const uint32_t inflow = inflowLocked(id);
		const bool springs = m_map.random(id, 3) < m_map.settings().riverChance;
		flow = inflow > 0 ? inflow + 1 : (springs ? 1 : 0);
	}
	return m_flows.emplace(id, flow).first->second;
}

double RiverNetwork::remainingLocked(const CornerId& id) const {
	const auto found = m_remaining.find(id);
	if (found != m_remaining.end()) return found->second;
	const RiverCorner corner = cornerLocked(id);
	double remaining = 0.0;
	if (corner.downstream) {
		// Downstream corners lie ever lower, so this ends.
		const WorldVector2 next = cornerLocked(*corner.downstream).position;
		remaining = remainingLocked(*corner.downstream) + glm::length(next - corner.position);
	}
	return m_remaining.emplace(id, remaining).first->second;
}

std::optional<CornerId> RiverNetwork::mainInflowLocked(const CornerId& id) const {
	std::optional<CornerId> main;
	uint32_t most = 0;
	for (const CornerId& neighbor : RegionMap::neighborsOf(id)) {
		if (!(cornerLocked(neighbor).downstream == id)) continue;
		const uint32_t flow = flowLocked(neighbor);
		if (flow <= most) continue;
		most = flow;
		main = neighbor;
	}
	return main;
}

WorldVector2 RiverNetwork::headingLocked(const CornerId& id) const {
	const RiverCorner corner = cornerLocked(id);
	// The piece next to the corner on the way to a neighboring one.
	const auto toward = [&](const CornerId& neighbor) {
		const WorldVector2 end = m_map.toWorld(
				glm::mix(m_map.corner(id), m_map.corner(neighbor), 1.0 / kPieces));
		return glm::normalize(end - corner.position);
	};
	const WorldVector2 out = toward(*corner.downstream);
	const std::optional<CornerId> inflow = mainInflowLocked(id);
	return inflow ? glm::normalize(out - toward(*inflow)) : out;
}

std::vector<WaterPiece> RiverNetwork::riverFrom(const CornerId& id) const {
	const uint32_t flow = flowLocked(id);
	if (flow == 0) return {};
	const RiverCorner start = cornerLocked(id);
	const RiverCorner end = cornerLocked(*start.downstream);
	const WorldVector2 planStart = m_map.corner(id);
	const WorldVector2 planEnd = m_map.corner(*start.downstream);
	const float narrow = halfWidthOf(flow - 1), wide = halfWidthOf(flow);

	std::vector<WaterPiece> pieces;
	WorldVector2 position = start.position;
	float level = start.level, halfWidth = narrow;
	for (int i = 1; i <= kPieces; i++) {
		const double t = static_cast<double>(i) / kPieces;
		WaterPiece piece;
		piece.from = position;
		piece.fromLevel = level;
		piece.fromHalfWidth = halfWidth;
		position = i == kPieces ? end.position : m_map.toWorld(glm::mix(planStart, planEnd, t));
		// Follows the land down, cuts through whatever rises again, and never
		// drops below the end of the stretch.
		level = std::min(level, std::max(m_map.baseHeight(position), end.level));
		halfWidth = glm::mix(narrow, wide, static_cast<float>(t));
		piece.to = position;
		piece.toLevel = level = i == kPieces ? end.level : level;
		piece.toHalfWidth = halfWidth;
		piece.depth = 0.8f + 0.2f * halfWidth;
		pieces.push_back(piece);
	}

	// Both ends agree with the next stretch, so that patterns run on.
	const auto runOf = [](const WaterPiece& piece) { return piece.to - piece.from; };
	double length = 0.0;
	for (const WaterPiece& piece : pieces) length += glm::length(runOf(piece));
	const double finish = remainingLocked(*start.downstream);
	const double scale = (remainingLocked(id) - finish) / length;
	double remaining = finish + length * scale;
	pieces.front().fromHeading = headingLocked(id);
	for (size_t i = 0; i < pieces.size(); i++) {
		WaterPiece& piece = pieces[i];
		piece.fromRemaining = remaining;
		remaining -= glm::length(runOf(piece)) * scale;
		piece.toRemaining = remaining;
		if (i + 1 < pieces.size()) {
			piece.toHeading = glm::normalize(pieces[i + 1].to - piece.from);
			pieces[i + 1].fromHeading = piece.toHeading;
		}
	}
	// Where rivers join, the smaller one ends at an angle.
	const bool runsOn = end.downstream && mainInflowLocked(*start.downstream) == id;
	pieces.back().toHeading = runsOn ? headingLocked(*start.downstream)
									 : glm::normalize(runOf(pieces.back()));
	return pieces;
}

std::vector<WaterPiece> RiverNetwork::lakeAt(const CornerId& id) const {
	const RiverCorner corner = cornerLocked(id);
	if (corner.sea || corner.downstream) return {};
	const uint32_t inflow = inflowLocked(id);
	if (inflow == 0) return {};
	WaterPiece lake;
	lake.from = lake.to = corner.position;
	lake.fromLevel = lake.toLevel = corner.level;
	lake.fromHalfWidth = lake.toHalfWidth = static_cast<float>(std::min(
			90.0 + 25.0 * std::sqrt(static_cast<double>(inflow)) + 40.0 * m_map.random(id, 4),
			kMaxHalfWidth));
	lake.depth = 7.0f;
	return {lake};
}

const RiverNetwork::Stretch& RiverNetwork::stretchLocked(const CornerId& id) const {
	const auto found = m_stretches.find(id);
	if (found != m_stretches.end()) return found->second;
	Stretch stretch;
	stretch.pieces = cornerLocked(id).downstream ? riverFrom(id) : lakeAt(id);
	if (!stretch.pieces.empty()) stretch.low = stretch.high = stretch.pieces.front().from;
	for (const WaterPiece& piece : stretch.pieces) {
		const double width = std::max(piece.fromHalfWidth, piece.toHalfWidth);
		stretch.low = glm::min(stretch.low, glm::min(piece.from, piece.to) - width);
		stretch.high = glm::max(stretch.high, glm::max(piece.from, piece.to) + width);
	}
	return m_stretches.emplace(id, std::move(stretch)).first->second;
}

std::vector<WaterPiece> RiverNetwork::piecesNear(
		const WorldVector2& low, const WorldVector2& high, double reach) const {
	const WorldVector2 from = low - reach, to = high + reach;
	// A stretch runs from a corner of its cell, moved by up to 0.3 border
	// lengths, to one that is a border and as much again away.
	const double margin = m_map.maxBend() + 2.6 * m_map.borderLength();
	const double column = m_map.borderLength() * std::sqrt(3.0), row = m_map.borderLength() * 1.5;
	const auto overlaps = [&](const WorldVector2& a, const WorldVector2& b) {
		return a.x <= to.x && b.x >= from.x && a.y <= to.y && b.y >= from.y;
	};

	std::vector<WaterPiece> result;
	const std::lock_guard<std::mutex> lock(m_mutex);
	const auto cell = [](double value) { return static_cast<int64_t>(std::floor(value)); };
	for (int64_t r = cell((from.y - margin) / row); r <= cell((to.y + margin) / row) + 1; r++) {
		const double shift = static_cast<double>(r) * 0.5;
		const int64_t last = cell((to.x + margin) / column - shift) + 1;
		for (int64_t q = cell((from.x - margin) / column - shift); q <= last; q++) {
			for (const bool south : {false, true}) {
				const Stretch& stretch = stretchLocked({{q, r}, south});
				if (stretch.pieces.empty() || !overlaps(stretch.low, stretch.high)) continue;
				for (const WaterPiece& piece : stretch.pieces) {
					const double width = std::max(piece.fromHalfWidth, piece.toHalfWidth);
					if (overlaps(glm::min(piece.from, piece.to) - width,
								glm::max(piece.from, piece.to) + width)) {
						result.push_back(piece);
					}
				}
			}
		}
	}
	return result;
}

RiverCorner RiverNetwork::corner(const CornerId& id) const {
	const std::lock_guard<std::mutex> lock(m_mutex);
	return cornerLocked(id);
}

uint32_t RiverNetwork::flow(const CornerId& id) const {
	const std::lock_guard<std::mutex> lock(m_mutex);
	return flowLocked(id);
}

}  // namespace bird
