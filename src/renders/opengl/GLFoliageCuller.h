#ifndef BIRD_GL_FOLIAGE_CULLER_H
#define BIRD_GL_FOLIAGE_CULLER_H

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "../../foliage/FoliageCulling.h"

namespace bird::gl {

class GLShader;

/** Draws that share prototype, level and band, to be culled per instance. */
struct FoliageCullRun {
	/** GL buffer of FoliageInstanceGpu records the draws refer to. */
	uint32_t instanceBuffer = 0;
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

/**
 * Culls foliage instances with a compute shader and writes the indirect
 * draws of those left. Needs GLCapabilities::gpuCulling; the renderer keeps
 * its instanced path for every other context.
 *
 * Per view: beginView(), add() every run, dispatch(), then draw each run
 * from visibleBuffer() and commandBuffer(). Several views may follow each
 * other in a frame. O(chunks) on the CPU, O(instances) on the GPU.
 */
class GLFoliageCuller {
   public:
	/** Where dispatch() placed a run's results. */
	struct Output {
		/** First record in visibleBuffer(). */
		uint32_t firstVisible = 0;
		/** First DrawElementsIndirectCommand in commandBuffer(). */
		uint32_t firstCommand = 0;
	};

	/** @throws std::runtime_error when the context lacks compute culling. */
	GLFoliageCuller();
	~GLFoliageCuller();
	GLFoliageCuller(const GLFoliageCuller&) = delete;
	GLFoliageCuller& operator=(const GLFoliageCuller&) = delete;

	/** Moves to buffers the GPU is no longer reading. */
	void beginFrame();
	/** Starts collecting the runs of one view. */
	void beginView();
	/**
	 * Adds a run to the view.
	 * @return Its index for output().
	 * @throws std::invalid_argument for a run without buffer, draws or meshes.
	 */
	size_t add(const FoliageCullRun& run);
	/** Culls every run of the view; changes the bound program and buffers. */
	void dispatch();

	/** Results of a run; valid from dispatch() to the next beginView(). */
	const Output& output(size_t run) const {
		return m_outputs.at(run);
	}
	uint32_t visibleBuffer() const {
		return m_frames[m_frame].visible.id;
	}
	uint32_t commandBuffer() const {
		return m_frames[m_frame].commands.id;
	}

	/**
	 * Ids of a run's surviving instances, unordered. Stalls until the GPU
	 * finishes: for tests and debugging only.
	 */
	std::vector<uint32_t> readVisibleIds(size_t run) const;

   private:
	/** A GPU buffer filled from the front over one frame. */
	struct Stream {
		uint32_t id = 0;
		uint32_t capacity = 0;	// bytes
		uint32_t used = 0;		// bytes
	};
	struct Frame {
		Stream segments;
		Stream runs;
		Stream commands;
		Stream visible;
	};
	struct Segment {
		uint32_t first;
		uint32_t count;
	};
	struct Command {
		uint32_t indexCount;
		uint32_t instanceCount;
		uint32_t firstIndex;
		int32_t baseVertex;
		uint32_t baseInstance;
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
	static_assert(sizeof(Command) == 20, "indirect command layout drift");

	/** Reserves bytes in a stream and uploads data (when not null). @return Byte offset. */
	static uint32_t append(Stream& stream, const void* data, size_t bytes);

	static constexpr uint32_t kFramesInFlight = 3;
	std::unique_ptr<GLShader> m_program;
	std::array<Frame, kFramesInFlight> m_frames;
	uint32_t m_frame = 0;

	std::vector<GpuRun> m_runs;
	std::vector<uint32_t> m_instanceBuffers;
	std::vector<uint32_t> m_segmentCounts;
	std::vector<Segment> m_segments;
	std::vector<Command> m_commands;
	std::vector<Output> m_outputs;
	uint32_t m_visibleRecords = 0;
};

}  // namespace bird::gl

#endif	// BIRD_GL_FOLIAGE_CULLER_H
