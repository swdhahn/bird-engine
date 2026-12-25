#ifndef BIRD_ML_CONTEXT_H
#define BIRD_ML_CONTEXT_H

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

#include "MLApi.h"
#include "MLBindings.h"
#include "MLFrameArena.h"
#include "MLGpuTimer.h"

namespace bird::metal {

/** How a texture is filtered and addressed. */
struct MLSamplerOptions {
	bool linear = true;
	bool mipmapped = false;
	bool clamp = false;
	/** Percentage-closer comparison (sampler2DShadow), LEQUAL as in OpenGL. */
	bool compare = false;
};

/**
 * The Metal device and the frame being recorded. Rendering is
 * single-threaded, so one context serves the process.
 *
 * Work may be recorded at any time, also between frames (loading textures,
 * baking an environment): it joins the frame recorded next. Uploads go into
 * a command buffer of their own that runs before the frame's, so a resource
 * may be created while a render pass is open.
 *
 * The context is never destroyed, because resources held by scripts and
 * caches may outlive the renderer.
 */
class MLContext {
   public:
	/** Frames the CPU may run ahead of the GPU. */
	static constexpr uint32_t kFramesInFlight = 3;

	/** @throws std::runtime_error without an Apple GPU on macOS 13 or newer. */
	static MLContext& current();
	/** Whether current() would succeed. */
	static bool isAvailable();

	id<MTLDevice> device() const { return m_device; }
	MLBindingTable& bindings() { return m_bindings; }
	MLGpuTimer& timer() { return *m_timer; }

	/** Command buffer of the frame being recorded. */
	id<MTLCommandBuffer> commandBuffer();
	/** Encoder for copies that must finish before the frame's own work. */
	id<MTLBlitCommandEncoder> uploads();
	/**
	 * Copies data into a buffer that lives until the uploads have run.
	 * Submits the uploads recorded so far whenever they hold much memory.
	 */
	id<MTLBuffer> stage(const void* data, size_t bytes);
	/** Memory that lives until the GPU has finished the frame being recorded. */
	MLFrameArena& arena();

	/** Number of the frame being recorded; arena memory lives this long. */
	uint64_t frame();
	/**
	 * Number of the submission being recorded. A resource last used by one
	 * greater than completedSubmission() may still be read by the GPU.
	 */
	uint64_t submission() const { return m_submission; }
	uint64_t completedSubmission() const { return m_completed->load(); }

	/** Submits the frame and starts the next one. */
	void endFrame(id<CAMetalDrawable> drawable);
	/** Submits everything recorded and waits for it: for reading results back. */
	void finish();

	id<MTLSamplerState> sampler(const MLSamplerOptions& options);
	/** Stands in for a texture that is not bound: opaque black, or depth 1. */
	const MLTextureBinding& fallbackTexture(MLTextureKind kind, bool depth) const;
	/**
	 * Zeros large enough for any uniform block that is not bound, preceded
	 * by the (0, 0, 0, 1) that an absent vertex stream reads.
	 */
	id<MTLBuffer> defaults() const { return m_defaults; }
	/** Offset of the zeros in defaults(). */
	static constexpr size_t kZerosOffset = MLFrameArena::kAlignment;

   private:
	MLContext();
	/** Waits for a free frame slot and begins recording into it. */
	void open();
	void submitUploads();
	void submit(id<MTLCommandBuffer> commands);
	void createFallbacks();

	id<MTLDevice> m_device;
	id<MTLCommandQueue> m_queue;
	id<MTLCommandBuffer> m_commands = nil;
	id<MTLCommandBuffer> m_uploadCommands = nil;
	id<MTLBlitCommandEncoder> m_uploads = nil;
	size_t m_stagedBytes = 0;

	struct FrameSlot {
		std::unique_ptr<MLFrameArena> arena;
		/** Last submission that reads the arena. */
		id<MTLCommandBuffer> last = nil;
	};
	std::array<FrameSlot, kFramesInFlight> m_slots;
	uint32_t m_slot = 0;
	std::unique_ptr<MLGpuTimer> m_timer;
	bool m_open = false;
	uint64_t m_frame = 1;
	uint64_t m_submission = 1;
	/** Shared with completion handlers, which run on a Metal thread. */
	std::shared_ptr<std::atomic<uint64_t>> m_completed;

	MLBindingTable m_bindings;
	std::array<id<MTLSamplerState>, 16> m_samplers{};
	std::array<MLTextureBinding, static_cast<size_t>(MLTextureKind::Count)> m_fallbacks;
	MLTextureBinding m_depthFallback;
	id<MTLBuffer> m_defaults;
};

}  // namespace bird::metal

#endif	// BIRD_ML_CONTEXT_H
