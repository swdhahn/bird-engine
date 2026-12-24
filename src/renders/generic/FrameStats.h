#ifndef BIRD_FRAMESTATS_H
#define BIRD_FRAMESTATS_H

#include <cstdint>

#include "../../util/Constants.h"

namespace bird {

/** Which part of the frame a GPU draw belongs to, for FrameStats. */
enum class DrawCategory : uint8_t { Scene = 0, Shadow = 1, Interface = 2 };

/**
 * What the renderer did during one frame. Read the last completed frame
 * through Application::getFrameStats() (C++ and Dart).
 */
class FrameStats {
   public:
	/** Every GPU draw call of the frame, all passes included. */
	uint32_t drawCalls = 0;
	/** Triangles submitted by those draws (instanced counts included). */
	uint64_t triangles = 0;
	/** Draw calls of the shadow pass (part of drawCalls). */
	uint32_t shadowDrawCalls = 0;
	/** Draw calls of the UI (part of drawCalls). */
	uint32_t interfaceDrawCalls = 0;
	/** Mesh draws that passed frustum culling. */
	uint32_t visibleMeshes = 0;
	/** Mesh draws rejected by frustum culling. */
	uint32_t culledMeshes = 0;
	/** Mesh draws skipped because their object is hidden. */
	uint32_t hiddenMeshes = 0;
	/** Shadow-casting mesh draws submitted to shadow views (summed over views). */
	uint32_t shadowCasters = 0;
	/** Mesh draws the spatial partition rejected with their cells (part of culledMeshes). */
	uint32_t partitionCulledMeshes = 0;
	/** Foliage chunk draws submitted (one per chunk and level of detail). */
	uint32_t foliageChunkDraws = 0;
	/** Foliage instances submitted to mesh levels of detail. */
	uint32_t foliageInstances = 0;
	/** Foliage instances submitted to impostors. */
	uint32_t foliageImpostors = 0;
	/** Bytes of foliage instance data uploaded to the GPU this frame. */
	uint64_t uploadBytes = 0;
	/** Lights evaluated this frame (hidden objects excluded). */
	uint32_t lights = 0;
	/** Wall-clock time of the frame in milliseconds. */
	float frameMilliseconds = 0.0f;
};

/**
 * Per-frame draw counting for backends. Rendering is single-threaded, so
 * the counter is a plain process-wide accumulator.
 */
namespace frame_stats {

/** Clears the accumulator at the start of a frame. */
BIRD_NO_EXPORT void beginFrame();
/** Selects the category subsequent draws are attributed to. */
BIRD_NO_EXPORT void setCategory(DrawCategory category);
/** Records one draw of `triangles` triangles in the current category. */
BIRD_NO_EXPORT void recordDraw(uint64_t triangles);
/** Records bytes of instance data sent to the GPU. */
BIRD_NO_EXPORT void recordUpload(uint64_t bytes);
/** The accumulator for the frame in progress. */
BIRD_NO_EXPORT FrameStats& current();

}  // namespace frame_stats

}  // namespace bird

#endif	// BIRD_FRAMESTATS_H
