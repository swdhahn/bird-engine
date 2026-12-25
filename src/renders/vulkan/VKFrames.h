#ifndef BIRD_VK_FRAMES_H
#define BIRD_VK_FRAMES_H

#include <array>
#include <memory>
#include <vector>

#include "VKCommands.h"
#include "VKGpuTimer.h"
#include "VKMemory.h"

namespace bird::vk {

/**
 * The frames being recorded and drawn at once. A frame begins when first
 * used after the previous one ended, which waits until the GPU is at most
 * kFramesInFlight - 1 frames behind; anything done between frames belongs to
 * the next one.
 */
class VKFrames {
   public:
	static constexpr uint32_t kFramesInFlight = 2;

	explicit VKFrames(VKContext& context);
	~VKFrames();
	VKFrames(const VKFrames&) = delete;
	VKFrames& operator=(const VKFrames&) = delete;

	/** The recorder of the frame's draws. */
	VKCommands& commands();
	/** Commands that run before those of commands(): copies into resources. */
	VkCommandBuffer uploadCommands();
	/** Memory that lasts until the GPU has finished the frame. */
	VKFrameMemory& memory();
	/** Measures parts of the frame; see VKGpuScope. */
	VKGpuTimer& timer();
	/** Semaphore for acquiring this frame's swapchain image. */
	VkSemaphore imageReady();
	/** A further command buffer of this frame, begun; submit it with the rest. */
	VkCommandBuffer beginCommandBuffer();

	/**
	 * Submits what was recorded so far; the frame goes on.
	 * @return The submission's number.
	 */
	uint64_t flush(const VKSubmitSync& sync = {});
	/** Marks the time in which the frame's memory and commands are in use. */
	void setDrawing(bool drawing) {
		m_drawing = drawing;
	}
	bool isDrawing() const {
		return m_drawing;
	}
	/** Counts frames, so that a slice of memory() can tell it expired. */
	uint64_t number() const {
		return m_number;
	}
	/** Submits what remains and ends the frame. */
	void end(const VKSubmitSync& sync = {});
	/** Submits and waits until the GPU has done everything. */
	void finish();

   private:
	struct Slot {
		VkCommandPool pool = VK_NULL_HANDLE;
		std::vector<VkCommandBuffer> buffers;
		size_t usedBuffers = 0;
		VkSemaphore imageReady = VK_NULL_HANDLE;
		std::unique_ptr<VKFrameMemory> memory;
		std::unique_ptr<VKGpuTimer> timer;
		uint64_t lastSubmission = 0;
	};
	/** Begins a frame unless one is going on. */
	Slot& slot();

	VKContext& m_context;
	std::shared_ptr<VKDevice> m_device;
	std::array<Slot, kFramesInFlight> m_slots;
	uint32_t m_index = 0;
	bool m_active = false;
	bool m_recording = false;
	bool m_drawing = false;
	uint64_t m_number = 1;
	VkCommandBuffer m_uploads = VK_NULL_HANDLE;
	VKCommands m_commands;
};

/**
 * Names and measures what commands() records while it exists. Must begin and
 * end outside of rendering, without a flush() in between.
 */
class VKGpuScope {
   public:
	/** @param name Shows as "GPU <name>" in diag::Profiler. */
	VKGpuScope(VKFrames& frames, const char* name) : m_frames(frames) {
		m_frames.timer().begin(m_frames.commands().handle(), name);
	}
	~VKGpuScope() {
		m_frames.timer().end(m_frames.commands().handle());
	}
	VKGpuScope(const VKGpuScope&) = delete;
	VKGpuScope& operator=(const VKGpuScope&) = delete;

   private:
	VKFrames& m_frames;
};

}  // namespace bird::vk

#endif	// BIRD_VK_FRAMES_H
