#include "FoliageTypes.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace bird::foliage {

namespace {

uint32_t pcgHash(uint32_t value) {
	const uint32_t state = value * 747796405u + 2891336453u;
	const uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

int16_t toSnorm16(float value) {
	const float clamped = std::clamp(value, -1.0f, 1.0f);
	return static_cast<int16_t>(std::lround(clamped * 32767.0f));
}

uint8_t toUnorm8(float value) {
	return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

}  // namespace

float rankFromId(uint32_t id) {
	// 24 bits keep the value exactly representable as a float below 1.
	return static_cast<float>(pcgHash(id) >> 8) * (1.0f / 16777216.0f);
}

float hashToUnit(uint32_t id, uint32_t salt) {
	return static_cast<float>(pcgHash(id ^ (salt * 0x9E3779B9u)) >> 8) * (1.0f / 16777216.0f);
}

uint16_t floatToHalf(float value) {
	uint32_t bits;
	std::memcpy(&bits, &value, sizeof(bits));
	const uint32_t sign = (bits >> 16) & 0x8000u;
	const uint32_t exponent = (bits >> 23) & 0xFFu;
	uint32_t mantissa = bits & 0x7FFFFFu;
	if (exponent == 0xFFu) {  // infinity or NaN
		return static_cast<uint16_t>(sign | 0x7C00u | (mantissa ? 0x200u : 0u));
	}
	const int32_t halfExponent = static_cast<int32_t>(exponent) - 127 + 15;
	if (halfExponent >= 0x1F) return static_cast<uint16_t>(sign | 0x7BFFu);	 // saturate
	if (halfExponent <= 0) {
		if (halfExponent < -10) return static_cast<uint16_t>(sign);
		mantissa |= 0x800000u;
		const uint32_t shift = static_cast<uint32_t>(14 - halfExponent);
		uint32_t half = mantissa >> shift;
		const uint32_t remainder = mantissa & ((1u << shift) - 1u);
		const uint32_t halfway = 1u << (shift - 1u);
		if (remainder > halfway || (remainder == halfway && (half & 1u))) half++;
		return static_cast<uint16_t>(sign | half);
	}
	uint32_t half = (static_cast<uint32_t>(halfExponent) << 10) | (mantissa >> 13);
	const uint32_t remainder = mantissa & 0x1FFFu;
	if (remainder > 0x1000u || (remainder == 0x1000u && (half & 1u))) half++;
	if (half >= 0x7C00u) half = 0x7BFFu;
	return static_cast<uint16_t>(sign | half);
}

float halfToFloat(uint16_t half) {
	const uint32_t sign = (static_cast<uint32_t>(half) & 0x8000u) << 16;
	const uint32_t exponent = (half >> 10) & 0x1Fu;
	uint32_t mantissa = half & 0x3FFu;
	uint32_t bits;
	if (exponent == 0) {
		if (mantissa == 0) {
			bits = sign;
		} else {
			int32_t e = -1;
			do {
				e++;
				mantissa <<= 1;
			} while ((mantissa & 0x400u) == 0);
			bits = sign | (static_cast<uint32_t>(127 - 15 - e) << 23) | ((mantissa & 0x3FFu) << 13);
		}
	} else if (exponent == 0x1F) {
		bits = sign | 0x7F800000u | (mantissa << 13);
	} else {
		bits = sign | ((exponent - 15 + 127) << 23) | (mantissa << 13);
	}
	float value;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

FoliageInstanceGpu pack(const FoliageInstance& instance) {
	FoliageInstanceGpu gpu{};
	gpu.position[0] = instance.position.x;
	gpu.position[1] = instance.position.y;
	gpu.position[2] = instance.position.z;
	const Quaternion q = glm::normalize(instance.rotation);
	gpu.rotation[0] = toSnorm16(q.x);
	gpu.rotation[1] = toSnorm16(q.y);
	gpu.rotation[2] = toSnorm16(q.z);
	gpu.rotation[3] = toSnorm16(q.w);
	gpu.scaleRank[0] = floatToHalf(instance.scale);
	gpu.scaleRank[1] = floatToHalf(instance.rank);
	gpu.variation[0] = toUnorm8(instance.tint);
	gpu.variation[1] = toUnorm8(hashToUnit(instance.id, 1u));  // sway phase
	gpu.variation[2] = toUnorm8(hashToUnit(instance.id, 2u));  // stiffness
	gpu.variation[3] = toUnorm8(hashToUnit(instance.id, 3u));  // variant / dither seed
	if (instance.own > 0.0f) {
		const long whole = std::clamp(std::lround(instance.own * 65535.0f), 1l, 65535l);
		gpu.variation[1] = static_cast<uint8_t>(whole >> 8);
		gpu.variation[2] = static_cast<uint8_t>(whole & 255);
	}
	gpu.id = instance.id;
	return gpu;
}

FoliageInstance fromFloats(const float* values, const Vector3& groundNormal, uint32_t id) {
	for (uint32_t i = 0; i < FOLIAGE_INSTANCE_FLOATS; i++) {
		if (!std::isfinite(values[i])) {
			throw std::invalid_argument("FoliageSystem: instance values must be finite");
		}
	}
	if (!(values[4] > 0.0f)) {
		throw std::invalid_argument("FoliageSystem: instance scale must be positive");
	}
	FoliageInstance instance;
	instance.position = Vector3(values[0], values[1], values[2]);
	const Quaternion yaw = glm::angleAxis(values[3], Vector3(0.0f, 1.0f, 0.0f));
	const float alignment = std::clamp(values[6], 0.0f, 1.0f);
	Quaternion tilt(1.0f, 0.0f, 0.0f, 0.0f);
	const float normalLength = glm::length(groundNormal);
	if (alignment > 0.0f && normalLength > 1e-4f) {
		const Vector3 n = groundNormal / normalLength;
		const Vector3 target = glm::normalize(glm::mix(Vector3(0.0f, 1.0f, 0.0f), n, alignment));
		tilt = glm::rotation(Vector3(0.0f, 1.0f, 0.0f), target);
	}
	instance.rotation = glm::normalize(tilt * yaw);
	instance.scale = values[4];
	instance.tint = std::clamp(values[5], 0.0f, 1.0f);
	instance.own = std::clamp(values[7], 0.0f, 1.0f);
	instance.id = id;
	// Quantized as the GPU stores it, so CPU prefix counts and shader tests agree.
	instance.rank = halfToFloat(floatToHalf(rankFromId(id)));
	return instance;
}

void toFloats(const FoliageInstance& instance, float* out) {
	out[0] = instance.position.x;
	out[1] = instance.position.y;
	out[2] = instance.position.z;
	// Yaw: the direction the rotated +X axis points in the XZ plane.
	const Vector3 axis = instance.rotation * Vector3(1.0f, 0.0f, 0.0f);
	out[3] = std::atan2(-axis.z, axis.x);
	out[4] = instance.scale;
	out[5] = instance.tint;
	const Vector3 up = instance.rotation * Vector3(0.0f, 1.0f, 0.0f);
	out[6] = up.y < 0.9999f ? 1.0f : 0.0f;
	out[7] = instance.own;
}

}  // namespace bird::foliage
