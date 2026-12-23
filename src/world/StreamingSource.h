#ifndef BIRD_WORLD_STREAMINGSOURCE_H
#define BIRD_WORLD_STREAMINGSOURCE_H

#include <vector>

#include "../scene/components/Component.h"
#include "../util/Constants.h"

namespace bird {

/**
 * Keeps the world loaded around its object: attach one to the player, or to
 * any place that must be ready before the camera arrives. Without a source,
 * WorldStreamer follows the active camera.
 */
class StreamingSource : public Component {
   public:
	~StreamingSource() override;
	void init() override;
	void deinit() override;

	/** Every initialized source. */
	BIRD_NO_EXPORT static const std::vector<StreamingSource*>& all();
};

}  // namespace bird

#endif	// BIRD_WORLD_STREAMINGSOURCE_H
