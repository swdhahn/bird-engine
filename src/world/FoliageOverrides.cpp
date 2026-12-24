#include "FoliageOverrides.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace bird {

namespace {

constexpr char kMagic[4] = {'B', 'F', 'O', 'V'};
constexpr uint32_t kVersion = 1;
constexpr uint32_t kMaxPrototypes = 4096;
/** Position (3), rotation (4), scale and tint. */
constexpr size_t kInstanceFloats = 9;
constexpr size_t kInstanceBytes = sizeof(uint32_t) + kInstanceFloats * sizeof(float);

template <typename T>
void put(std::vector<uint8_t>& bytes, const T& value) {
	const auto* data = reinterpret_cast<const uint8_t*>(&value);
	bytes.insert(bytes.end(), data, data + sizeof(T));
}

class ByteReader {
   public:
	ByteReader(const std::vector<uint8_t>& bytes, const std::string& source)
		: m_bytes(bytes), m_source(source) {}

	template <typename T>
	T get() {
		if (remaining() < sizeof(T)) fail("is truncated");
		T value;
		std::memcpy(&value, m_bytes.data() + m_cursor, sizeof(T));
		m_cursor += sizeof(T);
		return value;
	}
	/** An element count that the remaining bytes can actually hold. */
	uint32_t count(size_t elementBytes) {
		const uint32_t value = get<uint32_t>();
		if (value > remaining() / elementBytes) fail("is truncated");
		return value;
	}
	size_t remaining() const {
		return m_bytes.size() - m_cursor;
	}
	[[noreturn]] void fail(const char* what) const {
		throw std::runtime_error("FoliageOverrides: " + m_source + " " + what);
	}

   private:
	const std::vector<uint8_t>& m_bytes;
	const std::string& m_source;
	size_t m_cursor = 0;
};

}  // namespace

bool FoliageOverrides::isEmpty() const {
	return std::all_of(prototypes.begin(), prototypes.end(), [](const Prototype& prototype) {
		return prototype.removed.empty() && prototype.added.empty();
	});
}

std::vector<uint8_t> FoliageOverrides::toBytes() const {
	std::vector<uint8_t> bytes(kMagic, kMagic + 4);
	put(bytes, kVersion);
	put(bytes, static_cast<uint32_t>(prototypes.size()));
	for (const Prototype& prototype : prototypes) {
		put(bytes, static_cast<uint32_t>(prototype.removed.size()));
		for (uint32_t id : prototype.removed) put(bytes, id);
		put(bytes, static_cast<uint32_t>(prototype.added.size()));
		for (const FoliageInstance& i : prototype.added) {
			put(bytes, i.id);
			for (float value : {i.position.x, i.position.y, i.position.z, i.rotation.x,
						 i.rotation.y, i.rotation.z, i.rotation.w, i.scale, i.tint}) {
				put(bytes, value);
			}
		}
	}
	return bytes;
}

FoliageOverrides FoliageOverrides::parse(
		const std::vector<uint8_t>& bytes, const std::string& source) {
	ByteReader reader(bytes, source);
	for (char expected : kMagic) {
		if (reader.get<char>() != expected) reader.fail("is not a foliage override file");
	}
	if (reader.get<uint32_t>() != kVersion) reader.fail("has an unsupported version");
	FoliageOverrides result;
	const uint32_t prototypeCount = reader.count(2 * sizeof(uint32_t));
	if (prototypeCount > kMaxPrototypes) reader.fail("has too many prototypes");
	result.prototypes.resize(prototypeCount);
	for (Prototype& prototype : result.prototypes) {
		prototype.removed.resize(reader.count(sizeof(uint32_t)));
		for (uint32_t& id : prototype.removed) id = reader.get<uint32_t>();
		std::sort(prototype.removed.begin(), prototype.removed.end());
		prototype.added.resize(reader.count(kInstanceBytes));
		for (FoliageInstance& instance : prototype.added) {
			instance.id = reader.get<uint32_t>();
			float values[kInstanceFloats];
			for (float& value : values) {
				value = reader.get<float>();
				if (!std::isfinite(value)) reader.fail("holds a non-finite value");
			}
			instance.position = Vector3(values[0], values[1], values[2]);
			instance.rotation = Quaternion(values[6], values[3], values[4], values[5]);
			instance.scale = values[7];
			instance.tint = values[8];
			if (instance.id < kFirstPaintedId || !(instance.scale > 0.0f) ||
					!(glm::length(instance.rotation) > 0.5f)) {
				reader.fail("holds an invalid instance");
			}
			instance.rotation = glm::normalize(instance.rotation);
			instance.rank = foliage::rankFromId(instance.id);
		}
	}
	if (reader.remaining() != 0) reader.fail("has trailing bytes");
	return result;
}

}  // namespace bird
