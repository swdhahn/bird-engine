#ifndef BIRD_WATERWAVES_H
#define BIRD_WATERWAVES_H

#include "../terrain/TerrainGenerator.h"

namespace bird {

/**
 * How far the waves of assets/shaders/water.vert raise the water, in meters.
 * Follows the swell of the sea; the small ripples that the shader adds, up to
 * 0.12 m on any water, are left out, so lakes and rivers count as level.
 * @param water The still water at that place.
 * @param depth Meters of still water above the ground.
 * @param seconds The shaders' clock (GraphicsPipeline::getShaderTime).
 */
float waveHeight(const WaterSurface& water, float depth, const WorldVector2& position,
		double seconds);

}  // namespace bird

#endif	// !BIRD_WATERWAVES_H
