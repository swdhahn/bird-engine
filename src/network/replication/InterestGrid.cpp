#include "InterestGrid.h"

#include <cmath>
#include <stdexcept>

namespace bird {

void InterestGrid::rebuild(double reach, const std::vector<WorldVector3>& points) {
	if (!(reach > 0.0) || !std::isfinite(reach)) {
		throw std::invalid_argument("InterestGrid: the reach must be positive and finite");
	}
	m_cellSize = reach;
	m_entries.clear();
	m_entries.reserve(points.size());
	for (size_t index = 0; index < points.size(); index++) {
		m_entries.push_back({cellOf(points[index]), index});
	}
	std::sort(m_entries.begin(), m_entries.end());
}

InterestGrid::Cell InterestGrid::cellOf(const WorldVector3& point) const {
	// Clamped, because converting a value beyond the integer range is undefined.
	static constexpr double kFarthest = 4.0e18;
	const auto index = [this](double coordinate) {
		return static_cast<int64_t>(
				std::clamp(std::floor(coordinate / m_cellSize), -kFarthest, kFarthest));
	};
	return {index(point.x), index(point.z)};
}

}  // namespace bird
