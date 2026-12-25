//
// Created by Seth Hahn on 11/6/22.
//

#ifndef BIRD_GRAPHICSCONSTANTS_H
#define BIRD_GRAPHICSCONSTANTS_H

#include <cstdint>
#include <string>

#include "../util/Constants.h"

namespace bird {

/**
 * Supported rendering backend APIs.
 */
enum GraphicsPipelineType {
	GRAPHICS_PIPELINE_NONE,
	GRAPHICS_PIPELINE_OPENGL,
	GRAPHICS_PIPELINE_VULKAN,
	GRAPHICS_PIPELINE_METAL,
	GRAPHICS_PIPELINE_DIRECTX
};

/** Currently active graphics backend. */
extern GraphicsPipelineType CURRENT_GRAPHICS_PIPELINE;

/**
 * CURRENT_GRAPHICS_PIPELINE through a function call. Header templates use it:
 * code outside the engine library cannot link to the variable on Windows.
 */
BIRD_NO_EXPORT GraphicsPipelineType currentGraphicsPipeline();

/** Selects the backend without an Application, as tests that open a window do. */
BIRD_NO_EXPORT void setCurrentGraphicsPipeline(GraphicsPipelineType pipeline);

/**
 * Reads a backend name as given on the command line: "opengl", "vulkan" or
 * "metal".
 * @throws std::invalid_argument for any other name.
 */
BIRD_NO_EXPORT GraphicsPipelineType graphicsPipelineFromName(const std::string& name);

/** The name graphicsPipelineFromName() reads, or "none". */
BIRD_NO_EXPORT const char* graphicsPipelineName(GraphicsPipelineType pipeline);

/** Window width in screen coordinate points. */
extern uint32_t WINDOW_WIDTH;

/** Window height in screen coordinate points. */
extern uint32_t WINDOW_HEIGHT;

}  // namespace bird

#endif	// BIRD_GRAPHICSCONSTANTS_H
