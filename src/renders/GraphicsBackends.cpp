#include <stdexcept>

#include "generic/GraphicsBackend.h"
#include "generic/HostBackend.h"
#include "opengl/GLBackend.h"

namespace bird {

// The one place that names every graphics API this build contains.
GraphicsBackend& graphicsBackend(GraphicsPipelineType type) {
	switch (type) {
		case GRAPHICS_PIPELINE_NONE: {
			static HostBackend host;
			return host;
		}
		case GRAPHICS_PIPELINE_OPENGL: {
			static gl::GLBackend openGL;
			return openGL;
		}
		default:
			throw std::runtime_error("This build does not contain the requested graphics backend.");
	}
}

GraphicsBackend& activeGraphicsBackend() {
	return graphicsBackend(currentGraphicsPipeline());
}

}  // namespace bird
