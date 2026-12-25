#ifndef BIRD_ML_FOLIAGE_CULLER_H
#define BIRD_ML_FOLIAGE_CULLER_H

#include <array>
#include <cstdint>
#include <vector>

#include "../../foliage/FoliageCulling.h"
#include "../generic/GpuLayouts.h"
#include "MLContext.h"
#include "MLShader.h"

namespace bird::metal {

/** Draws that share prototype, level and band, to be culled per instance. */
struct FoliageCullRun {
	/** FoliageInstanceGpu records the draws refer to. */
	id<MTLBuffer> instances = nil;
	const FoliageDraw* draws = nullptr;
	size_t drawCount = 0;
	/** Index count of each sub-mesh; one indirect draw is made for each. */
	std::vector<uint32_t> indexCounts;
	Frustum frustum;
	Vector3 cameraPosition{0.0f};
	Vector3 systemOrigin{0.0f};
	/** Band near and far, crossfade width, extra radius for sway and bending. */
	Vector4 lodBand{0.0f};
	/** Falloff start, end, floor, fade width. */
	Vector4 density{0.0f, 0.0f, 1.0f, 0.0f};
	/** Bounding sphere in object space: center and radius. */
	Vector4 sphere{0.0f};
};

/** Where dispatch() places the results of a run. */
struct FoliageCullOutput {
	/** First of the run's visible instances. */
	uint32_t firstVisible = 0;
	/** First of the run's indirect commands, one per sub-mesh. */
	uint32_t firstCommand = 0;
};

/**
 * Culls foliage instances with a compute shader and writes the indirect
 * draws of those left.
 *
 * Per frame: beginFrame(), add() the runs of every view, dispatch() once,
 * then draw each run from visible() and commands(). All views share one
 * compute pass, whose dispatches may overlap. O(chunks) on the CPU,
 * O(instances) on the GPU.
 */
class MLFoliageCuller {
   public:
	/** @throws ShaderBinaryError when the baked shader is missing. */
	MLFoliageCuller();

	void beginFrame();
	/** @throws std::invalid_argument for a run without buffer, draws or meshes. */
	FoliageCullOutput add(const FoliageCullRun& run);
	/** Records the compute pass. No render pass may be open. */
	void dispatch();

	/** Surviving instances of a run; valid after dispatch(). */
	MLSlice visible(const FoliageCullOutput& output) const {
		return m_visibleSlice.at(output.firstVisible * sizeof(FoliageInstanceGpu));
	}
	/** Indirect command of a run's sub-mesh; valid after dispatch(). */
	MLSlice command(const FoliageCullOutput& output, uint32_t subMesh) const {
		return m_commandSlice.at((output.firstCommand + subMesh) * sizeof(IndirectDrawCommand));
	}

   private:
	struct Segment {
		uint32_t first;
		uint32_t count;
	};
	/** Mirrors Run in foliage_cull.comp (std430). */
	struct GpuRun {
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
	static_assert(sizeof(GpuRun) == 192, "foliage_cull.comp Run layout drift");

	MLShader m_program;
	std::vector<GpuRun> m_runs;
	std::vector<id<MTLBuffer>> m_instances;
	std::vector<uint32_t> m_segmentCounts;
	std::vector<Segment> m_segments;
	std::vector<IndirectDrawCommand> m_commands;
	uint32_t m_visibleCount = 0;
	/** GPU memory for visible instances, one buffer per frame in flight. */
	std::array<id<MTLBuffer>, MLContext::kFramesInFlight> m_visible{};
	MLSlice m_visibleSlice;
	MLSlice m_commandSlice;
};

}  // namespace bird::metal

#endif	// BIRD_ML_FOLIAGE_CULLER_H
