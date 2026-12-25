#ifndef BIRD_ML_SLOTS_H
#define BIRD_ML_SLOTS_H

#include <cstdint>

/**
 * Where each GLSL binding lands in Metal's argument tables. The baker writes
 * these slots into the MSL and the runtime binds to them, so neither needs
 * to look a name up. Uniform blocks and samplers keep their GLSL binding as
 * the buffer, texture and sampler index.
 */
namespace bird::metal::slots {

/** Buffer holding the push_constant block. */
constexpr uint32_t kPushConstants = 14;
/**
 * First of the buffers fed by vertex attributes: location L reads buffer
 * kFirstStream + L. Compute stages have no attributes and place the storage
 * block at binding N here instead.
 */
constexpr uint32_t kFirstStream = 16;

/** Uniform blocks a stage may bind (GLSL bindings 0 to kUniformBlocks - 1). */
constexpr uint32_t kUniformBlocks = kPushConstants;
/** Textures, each with its sampler. Metal allows 16 samplers per stage. */
constexpr uint32_t kTextures = 16;
/**
 * Storage image at binding N of a compute stage is texture
 * kFirstStorageImage + N, so that it never meets a sampler's texture.
 */
constexpr uint32_t kFirstStorageImage = kTextures;
/** Vertex attribute locations, or storage blocks of a compute stage. */
constexpr uint32_t kStreams = 14;

/** Size of the largest push_constant block, as the baker enforces it. */
constexpr uint32_t kPushConstantBytes = 128;

}  // namespace bird::metal::slots

#endif	// BIRD_ML_SLOTS_H
