#ifndef BIRD_NETWORK_REPLICATION_NETFIELD_H
#define BIRD_NETWORK_REPLICATION_NETFIELD_H

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "../../util/Math.h"
#include "../wire/Quantize.h"

namespace bird {

class Component;

/** Range and precision that shrink a replicated float or float vector. */
struct NetQuant {
	float minimum = 0.0f;
	float maximum = 1.0f;
	float precision = 0.01f;
};

/**
 * Converts one component field to and from words of at most 32 bits. Equal
 * words mean "unchanged", so comparison happens after quantization.
 */
struct NetFieldCodec {
	/** Significant bits of each word. */
	std::vector<uint8_t> bits;
	/** Writes the words. Returns false, leaving them alone, when a value is non-finite. */
	std::function<bool(const Component&, uint32_t* words)> capture;
	/** Sets the field. Returns false when no encoder can have produced the words. */
	std::function<bool(Component&, const uint32_t* words)> apply;
};

struct ReplicatedField {
	std::string name;
	std::shared_ptr<const NetFieldCodec> codec;
};

/**
 * A component whose replicated fields differ from one instance to the next,
 * as in scripts. The fields must be complete when the object is spawned.
 */
class ReplicatedFieldSource {
   public:
	virtual ~ReplicatedFieldSource() = default;
	virtual const std::vector<ReplicatedField>& _replicatedFields() const = 0;
};

namespace net {

/** Packs a finite rotation into 32 bits. */
inline uint32_t packRotation(const Quaternion& rotation) {
	uint8_t bytes[4] = {};
	BitWriter writer(bytes, sizeof(bytes));
	writeRotation(writer, rotation);
	uint32_t word = 0;
	BitReader(bytes, sizeof(bytes)).bits(word, 32);
	return word;
}

inline bool unpackRotation(uint32_t word, Quaternion& out) {
	uint8_t bytes[4] = {};
	BitWriter(bytes, sizeof(bytes)).bits(word, 32);
	BitReader reader(bytes, sizeof(bytes));
	return readRotation(reader, out);
}

inline bool packFloat(float value, uint32_t& word) {
	if (!std::isfinite(value)) return false;
	std::memcpy(&word, &value, sizeof(word));
	return true;
}

inline bool unpackFloat(uint32_t word, float& out) {
	std::memcpy(&out, &word, sizeof(out));
	return std::isfinite(out);
}

template <typename T>
constexpr int kFloatCount = std::is_same_v<T, float>	 ? 1
							: std::is_same_v<T, Vector2> ? 2
							: std::is_same_v<T, Vector3> ? 3
							: std::is_same_v<T, Vector4> ? 4
														 : 0;

template <typename T>
constexpr bool kReplicable = std::is_arithmetic_v<T> || std::is_enum_v<T> ||
							 std::is_same_v<T, Quaternion> || kFloatCount<T> != 0;

/**
 * Builds the codec of a field of type T.
 * @param getter Callable `T(const Component&)`.
 * @param setter Callable `void(Component&, const T&)`.
 * @throws std::invalid_argument when `quant` is invalid or T holds no floats.
 */
template <typename T, typename Getter, typename Setter>
NetFieldCodec makeCodec(Getter getter, Setter setter, const std::optional<NetQuant>& quant) {
	static_assert(kReplicable<T>, "this field type cannot be replicated");
	NetFieldCodec codec;
	if constexpr (kFloatCount<T> != 0) {
		std::optional<QuantizedRange> range;
		if (quant) range.emplace(quant->minimum, quant->maximum, quant->precision);
		codec.bits.assign(kFloatCount<T>, static_cast<uint8_t>(range ? range->bitCount() : 32));
		codec.capture = [getter, range](const Component& component, uint32_t* words) {
			const T value = getter(component);
			float parts[kFloatCount<T>];
			std::memcpy(parts, &value, sizeof(parts));
			for (float part : parts) {
				if (!std::isfinite(part)) return false;
			}
			for (int i = 0; i < kFloatCount<T>; i++) {
				if (range) {
					words[i] = range->encode(parts[i]);
				} else {
					packFloat(parts[i], words[i]);
				}
			}
			return true;
		};
		codec.apply = [setter, range](Component& component, const uint32_t* words) {
			float parts[kFloatCount<T>];
			for (int i = 0; i < kFloatCount<T>; i++) {
				if (range) {
					if (words[i] > range->maximumRaw()) return false;
					parts[i] = range->decode(words[i]);
				} else if (!unpackFloat(words[i], parts[i])) {
					return false;
				}
			}
			T value;
			std::memcpy(&value, parts, sizeof(parts));
			setter(component, value);
			return true;
		};
		return codec;
	} else {
		if (quant) {
			throw std::invalid_argument("replicated: only float fields accept a NetQuant");
		}
		if constexpr (std::is_same_v<T, Quaternion>) {
			codec.bits = {32};
			codec.capture = [getter](const Component& component, uint32_t* words) {
				const Quaternion value = getter(component);
				if (!std::isfinite(value.x + value.y + value.z + value.w)) return false;
				words[0] = packRotation(value);
				return true;
			};
			codec.apply = [setter](Component& component, const uint32_t* words) {
				Quaternion value;
				if (!unpackRotation(words[0], value)) return false;
				setter(component, value);
				return true;
			};
		} else {
			static_assert(sizeof(T) <= 8, "unexpected scalar size");
			codec.bits = sizeof(T) == 8 ? std::vector<uint8_t>{32, 32}
										: std::vector<uint8_t>{static_cast<uint8_t>(
												  std::is_same_v<T, bool> ? 1 : 32)};
			codec.capture = [getter](const Component& component, uint32_t* words) {
				const T value = getter(component);
				if constexpr (std::is_floating_point_v<T>) {
					if (!std::isfinite(value)) return false;
				}
				uint64_t raw = 0;
				if constexpr (sizeof(T) == 8) {
					std::memcpy(&raw, &value, sizeof(value));
					words[1] = static_cast<uint32_t>(raw >> 32);
				} else {
					raw = static_cast<uint32_t>(value);
				}
				words[0] = static_cast<uint32_t>(raw);
				return true;
			};
			codec.apply = [setter](Component& component, const uint32_t* words) {
				T value;
				if constexpr (sizeof(T) == 8) {
					const uint64_t raw = (static_cast<uint64_t>(words[1]) << 32) | words[0];
					std::memcpy(&value, &raw, sizeof(value));
					if constexpr (std::is_floating_point_v<T>) {
						if (!std::isfinite(value)) return false;
					}
				} else {
					value = static_cast<T>(words[0]);
				}
				setter(component, value);
				return true;
			};
		}
		return codec;
	}
}

}  // namespace net
}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_NETFIELD_H
