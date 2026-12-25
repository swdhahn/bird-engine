#include "FoliageCullBatch.h"

#include <algorithm>
#include <stdexcept>

namespace bird::foliage {

void CullBatch::clear() {
	m_runs.clear();
	m_segments.clear();
	m_commands.clear();
	m_groupCounts.clear();
	m_visibleCapacity = 0;
}

size_t CullBatch::add(const CullRun& run) {
	if (run.drawCount == 0 || run.indexCounts.empty()) {
		throw std::invalid_argument("CullBatch: a run needs draws and meshes");
	}
	GpuCullRun gpu;
	std::copy(run.frustum.planes.begin(), run.frustum.planes.end(), gpu.planes.begin());
	gpu.cameraPosition = Vector4(run.cameraPosition, 0.0f);
	gpu.systemOrigin = Vector4(run.systemOrigin, 0.0f);
	gpu.lodBand = run.bounds.lodBand;
	gpu.density = run.bounds.density;
	gpu.sphere = run.bounds.sphere;
	gpu.firstSegment = static_cast<uint32_t>(m_segments.size());
	gpu.firstVisible = m_visibleCapacity;
	gpu.firstCommand = static_cast<uint32_t>(m_commands.size());
	gpu.commandCount = static_cast<uint32_t>(run.indexCounts.size());
	for (size_t i = 0; i < run.drawCount; i++) {
		const FoliageDraw& draw = run.draws[i];
		for (uint32_t done = 0; done < draw.instanceCount; done += kGroupSize) {
			m_segments.push_back(
					{draw.firstInstance + done, std::min(kGroupSize, draw.instanceCount - done)});
		}
		m_visibleCapacity += draw.instanceCount;
	}
	for (const uint32_t indices : run.indexCounts) m_commands.push_back({indices, 0, 0, 0, 0});
	m_groupCounts.push_back(static_cast<uint32_t>(m_segments.size()) - gpu.firstSegment);
	m_runs.push_back(gpu);
	return m_runs.size() - 1;
}

void CullBatch::place(uint32_t firstSegment, uint32_t firstVisible, uint32_t firstCommand) {
	for (GpuCullRun& run : m_runs) {
		run.firstSegment += firstSegment;
		run.firstVisible += firstVisible;
		run.firstCommand += firstCommand;
	}
}

}  // namespace bird::foliage
