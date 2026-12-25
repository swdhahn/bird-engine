#ifndef BIRD_ML_VERTEX_LAYOUT_H
#define BIRD_ML_VERTEX_LAYOUT_H

#include <array>
#include <cstdint>

#include "MLApi.h"
#include "MLSlots.h"

namespace bird::metal {

/** Attribute locations shared by every engine shader, as in gl::GLMesh. */
namespace attribute {
constexpr uint32_t kPosition = 0;
constexpr uint32_t kNormal = 1;
constexpr uint32_t kTexCoord = 2;
constexpr uint32_t kTangent = 3;
constexpr uint32_t kJoints = 4;
constexpr uint32_t kWeights = 5;
/** First of the per-instance streams of foliage (7 to 10). */
constexpr uint32_t kFirstInstance = 7;
/** Offset added to every foliage instance; constant during a draw. */
constexpr uint32_t kInstanceOrigin = 11;
}  // namespace attribute

/**
 * How one attribute location reads its buffer. Every location has a buffer
 * slot of its own, so interleaved vertices bind one buffer several times at
 * different offsets.
 */
struct MLVertexStream {
	/** MTLVertexFormat; Invalid makes the location read one constant value. */
	uint8_t format = MTLVertexFormatInvalid;
	uint8_t stride = 0;
	bool perInstance = false;

	bool operator==(const MLVertexStream& other) const {
		return format == other.format && stride == other.stride &&
			   perInstance == other.perInstance;
	}
};

using MLVertexLayout = std::array<MLVertexStream, slots::kStreams>;

}  // namespace bird::metal

#endif	// BIRD_ML_VERTEX_LAYOUT_H
