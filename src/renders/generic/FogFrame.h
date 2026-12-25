#ifndef BIRD_FOG_FRAME_H
#define BIRD_FOG_FRAME_H

#include "../../scene/Camera.h"
#include "../../util/Math.h"
#include "Bounds.h"

namespace bird {

/** Camera state fog needs for one frame. */
struct FogFrameInfo {
	Matrix4 viewProjection{1.0f};
	/** Relative to renderOrigin, like every coordinate here. */
	Vector3 cameraPosition{0.0f};
	WorldVector3 renderOrigin{0.0};
	Frustum frustum;
	float deltaSeconds = 0.0f;
	/** Identifies the camera; a change discards the fog's history. */
	const void* camera = nullptr;
};

namespace fog {

/** Follows fog from frame to frame. */
class FrameTracker {
   public:
	/**
	 * Moves the density pattern with the wind for one frame.
	 * @return How far it moved in total.
	 */
	const WorldVector3& advance(const WorldEnvironment& environment, float seconds);
	/** Whether the view jumped since the last call, so that no history fits. */
	bool isCut(const FogFrameInfo& frame);

   private:
	WorldVector3 m_drift{0.0};
	const void* m_camera = nullptr;
	WorldVector3 m_cameraPosition{0.0};
};

}  // namespace fog
}  // namespace bird

#endif	// BIRD_FOG_FRAME_H
