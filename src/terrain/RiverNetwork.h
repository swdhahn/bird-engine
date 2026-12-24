#ifndef BIRD_TERRAIN_RIVERNETWORK_H
#define BIRD_TERRAIN_RIVERNETWORK_H

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#include "RegionMap.h"

namespace bird {

/** A straight piece of a river, or a round lake when both ends coincide. World space. */
struct WaterPiece {
	WorldVector2 from{0.0}, to{0.0};
	/** Height of the water surface at either end. Never rises from `from` to `to`. */
	float fromLevel = 0.0f, toLevel = 0.0f;
	/** From the middle of the water to its edge, in meters; at most this far for a lake. */
	float fromHalfWidth = 0.0f, toHalfWidth = 0.0f;
	/** Greatest depth of the water in meters. */
	float depth = 0.0f;
	/** Unit vectors in which the river runs at either end, shared with the piece beyond. */
	WorldVector2 fromHeading{0.0}, toHeading{0.0};
	/** Meters left to the river's end, along borders without their bends. */
	double fromRemaining = 0.0, toRemaining = 0.0;

	/** Meters from a position to the water's edge, negative in the water. */
	float gapTo(const WorldVector2& position) const;
	/** Where along the piece a position lies: 0 at its start, 1 at its end. */
	float along(const WorldVector2& position) const;
};

/** Which way the water at a corner of three regions goes. */
struct RiverCorner {
	WorldVector2 position{0.0};
	/** RegionMap::continent() here: water runs toward lower values. */
	float continent = 0.0f;
	/** Water level of a river at this corner. */
	float level = 0.0f;
	/** The corner lies out at sea, where rivers have ended. */
	bool sea = false;
	/** The lowest neighbor, if lower than this. Neither at sea nor in a hollow. */
	std::optional<CornerId> downstream;
};

/**
 * Rivers along the borders of a RegionMap. At each corner, water takes the
 * border toward the lowest neighboring corner; where all are higher, a lake
 * gathers it. Rivers therefore join on their way and end in the ocean or in
 * a lake. Results depend on the map alone. Any thread.
 */
class RiverNetwork {
   public:
	/** @param map Must outlive this. */
	explicit RiverNetwork(const RegionMap& map) : m_map(map) {}

	/**
	 * All water with an edge within `reach` meters of a rectangle, and perhaps
	 * some beyond. O(corners nearby) once their rivers are known.
	 */
	std::vector<WaterPiece> piecesNear(
			const WorldVector2& low, const WorldVector2& high, double reach) const;

	RiverCorner corner(const CornerId& id) const;
	/**
	 * Stretches of river upstream of a corner, counting the one that leaves
	 * it; 0 where no river leaves. O(1) once known, else O(stretches).
	 */
	uint32_t flow(const CornerId& id) const;

	/** Widest that any river or lake gets, from its middle, in meters. */
	static constexpr double kMaxHalfWidth = 190.0;

   private:
	struct Stretch {
		std::vector<WaterPiece> pieces;
		WorldVector2 low{0.0}, high{0.0};
	};

	// These expect m_mutex to be held.
	const RiverCorner& cornerLocked(const CornerId& id) const;
	uint32_t inflowLocked(const CornerId& id) const;
	uint32_t flowLocked(const CornerId& id) const;
	/** Meters from a corner to where its water ends, along straight borders. */
	double remainingLocked(const CornerId& id) const;
	/** Which way the main river runs at a corner that has one downstream. */
	WorldVector2 headingLocked(const CornerId& id) const;
	/** The upstream corner that sends the most water, if any does. */
	std::optional<CornerId> mainInflowLocked(const CornerId& id) const;
	const Stretch& stretchLocked(const CornerId& id) const;
	std::vector<WaterPiece> riverFrom(const CornerId& id) const;
	std::vector<WaterPiece> lakeAt(const CornerId& id) const;

	const RegionMap& m_map;
	mutable std::mutex m_mutex;
	// A few dozen bytes for each square kilometer seen, hence never emptied.
	mutable std::unordered_map<CornerId, RiverCorner, RegionIdHash> m_corners;
	mutable std::unordered_map<CornerId, uint32_t, RegionIdHash> m_flows;
	mutable std::unordered_map<CornerId, double, RegionIdHash> m_remaining;
	mutable std::unordered_map<CornerId, Stretch, RegionIdHash> m_stretches;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_RIVERNETWORK_H
