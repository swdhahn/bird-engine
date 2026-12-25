#ifndef BIRD_ML_GPU_TIMER_H
#define BIRD_ML_GPU_TIMER_H

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "MLApi.h"

namespace bird::metal {

/**
 * Development aid: with BIRD_ML_GPU_TIMES set, prints the average GPU time of
 * every render pass, by name, once per kReportFrames, and the time between
 * finished frames. Vertex and fragment
 * work are listed apart, because an Apple GPU overlaps those of different
 * passes; the times of all passes may add up to more than the frame's.
 */
class MLGpuTimer {
   public:
	static constexpr uint32_t kReportFrames = 240;

	/** @param slots Frames in flight. */
	MLGpuTimer(id<MTLDevice> device, uint32_t slots);

	/** Times a pass that is about to be encoded. */
	void time(MTLRenderPassDescriptor* pass, const char* name);
	/** Reads a frame the GPU has finished, then records the next into its slot. */
	void beginFrame(uint32_t slot, id<MTLCommandBuffer> finished);

   private:
	struct Slot {
		id<MTLCounterSampleBuffer> samples = nil;
		std::vector<std::string> passes;
	};
	struct Total {
		double vertexMs = 0.0;
		double fragmentMs = 0.0;
	};

	void report();

	std::vector<Slot> m_slots;	// empty while disabled
	uint32_t m_slot = 0;
	std::map<std::string, Total> m_totals;
	double m_frameMs = 0.0;
	double m_lastEnd = 0.0;
	uint32_t m_frames = 0;
};

}  // namespace bird::metal

#endif	// BIRD_ML_GPU_TIMER_H
