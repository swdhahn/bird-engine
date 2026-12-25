#ifndef BIRD_GL_FOLIAGE_CULLER_H
#define BIRD_GL_FOLIAGE_CULLER_H

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "../../foliage/FoliageCullBatch.h"

namespace bird::gl {

class GLShader;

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
		/** First IndirectDrawCommand in commandBuffer(). */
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
	 * @param instanceBuffer GL buffer of the FoliageInstanceGpu records drawn.
	 * @return Its index for output().
	 * @throws std::invalid_argument for a run without buffer, draws or meshes.
	 */
	size_t add(uint32_t instanceBuffer, const foliage::CullRun& run);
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

	/** Reserves bytes in a stream and uploads data (when not null). @return Byte offset. */
	static uint32_t append(Stream& stream, const void* data, size_t bytes);

	static constexpr uint32_t kFramesInFlight = 3;
	std::unique_ptr<GLShader> m_program;
	std::array<Frame, kFramesInFlight> m_frames;
	uint32_t m_frame = 0;

	foliage::CullBatch m_batch;
	std::vector<uint32_t> m_instanceBuffers;
	std::vector<Output> m_outputs;
};

}  // namespace bird::gl

#endif	// BIRD_GL_FOLIAGE_CULLER_H
