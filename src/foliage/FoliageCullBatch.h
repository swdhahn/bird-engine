#ifndef BIRD_FOLIAGE_CULL_BATCH_H
#define BIRD_FOLIAGE_CULL_BATCH_H

#include <array>
#include <vector>

#include "FoliageFrame.h"

namespace bird::foliage {

/** Draws that share prototype, level and band, to be culled per instance. */
struct BIRD_NO_EXPORT CullRun {
	const FoliageDraw* draws = nullptr;
	size_t drawCount = 0;
	/** Index count of each sub-mesh; one indirect draw is made for each. */
	std::vector<uint32_t> indexCounts;
	Frustum frustum;
	Vector3 cameraPosition{0.0f};
	/** Origin of the system relative to the render origin. */
	Vector3 systemOrigin{0.0f};
	CullBounds bounds;
};

/** Consecutive instances that one workgroup of foliage_cull.comp culls. */
struct BIRD_NO_EXPORT CullSegment {
	uint32_t first;
	uint32_t count;
};

/** Mirrors Run in foliage_cull.comp (std430). */
struct BIRD_NO_EXPORT GpuCullRun {
	std::array<Vector4, 6> planes;
	Vector4 cameraPosition;
	Vector4 systemOrigin;
	Vector4 lodBand;
	Vector4 density;
	Vector4 sphere;
	uint32_t firstSegment;
	uint32_t firstVisible;
	uint32_t firstCommand;
	uint32_t commandCount;
};
static_assert(sizeof(GpuCullRun) == 192, "foliage_cull.comp Run layout drift");

/**
 * Builds the inputs of foliage_cull.comp for a number of runs. The ranges a
 * run refers to count from the start of the batch until place() moves them.
 */
class BIRD_NO_EXPORT CullBatch {
   public:
	/** Instances per workgroup, as in foliage_cull.comp. */
	static constexpr uint32_t kGroupSize = 64;

	void clear();
	/**
	 * O(instances / kGroupSize).
	 * @return The run's index.
	 * @throws std::invalid_argument for a run without draws or meshes.
	 */
	size_t add(const CullRun& run);
	/** Tells the runs which elements of the GPU's buffers the batch starts at. */
	void place(uint32_t firstSegment, uint32_t firstVisible, uint32_t firstCommand);

	const std::vector<GpuCullRun>& runs() const {
		return m_runs;
	}
	const std::vector<CullSegment>& segments() const {
		return m_segments;
	}
	/** The draws of what is left of each run, without instances so far. */
	const std::vector<IndirectDrawCommand>& commands() const {
		return m_commands;
	}
	/** Workgroups that cull a run. */
	uint32_t groupCount(size_t run) const {
		return m_groupCounts.at(run);
	}
	/** Records needed for the survivors, should every instance be one. */
	uint32_t visibleCapacity() const {
		return m_visibleCapacity;
	}

   private:
	std::vector<GpuCullRun> m_runs;
	std::vector<CullSegment> m_segments;
	std::vector<IndirectDrawCommand> m_commands;
	std::vector<uint32_t> m_groupCounts;
	uint32_t m_visibleCapacity = 0;
};

}  // namespace bird::foliage

#endif	// BIRD_FOLIAGE_CULL_BATCH_H
