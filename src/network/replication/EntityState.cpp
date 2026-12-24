#include "EntityState.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

#include "../../scene/WorldObject.h"
#include "../../scene/components/Component.h"
#include "../../serialization/ComponentRegistry.h"
#include "Limits.h"

namespace bird {
namespace {

/** Positions travel in steps of 1/512 m, on a grid that reaches past any world. */
constexpr double kPositionSteps = 512.0;
constexpr unsigned kLowBits = 20;
/** Centres the low word on the origin: it spans -1024 m to 1024 m there. */
constexpr int64_t kLowBias = int64_t{1} << (kLowBits - 1);

void hashText(uint32_t& hash, const std::string& text) {
	for (const char character : text) {
		hash = (hash ^ static_cast<unsigned char>(character)) * 16777619u;
	}
	hash = (hash ^ 0xffu) * 16777619u;
}

}  // namespace

EntityState::EntityState(WorldObject& object)
	: m_object(&object), m_componentRevision(object.getComponentRevision()) {
	for (int axis = 0; axis < 3; axis++) {
		m_bits.push_back(kLowBits);
		m_bits.push_back(32);
	}
	m_bits.insert(m_bits.end(), 4, 32);	 // rotation, then scale
	for (const auto& component : object.getComponents()) {
		const ComponentDescriptor* descriptor =
				ComponentRegistry::instance().findForComponent(*component);
		if (descriptor == nullptr) continue;
		const auto bind = [&](const std::string& name,
								  const std::shared_ptr<const NetFieldCodec>& codec) {
			m_bindings.push_back({component.get(), codec, m_bits.size()});
			m_bits.insert(m_bits.end(), codec->bits.begin(), codec->bits.end());
			hashText(m_hash, descriptor->typeName);
			hashText(m_hash, name);
		};
		for (const FieldDescriptor& field : descriptor->fields) {
			if (field.net) bind(field.name, field.net);
		}
		if (const auto* source = dynamic_cast<const ReplicatedFieldSource*>(component.get())) {
			for (const ReplicatedField& field : source->_replicatedFields()) {
				bind(field.name, field.codec);
			}
		}
	}
	for (const uint8_t bits : m_bits) m_hash = (m_hash ^ bits) * 16777619u;
	const size_t total = std::accumulate(m_bits.begin(), m_bits.end(), m_bits.size());
	if (total > kMaxBits) {
		throw std::length_error("EntityState: replicated fields exceed one datagram");
	}
}

void EntityState::refreshBindings() {
	if (m_object->getComponentRevision() == m_componentRevision) return;
	m_componentRevision = m_object->getComponentRevision();
	const auto& components = m_object->getComponents();
	for (Binding& binding : m_bindings) {
		const bool present = std::any_of(components.begin(), components.end(),
				[&](const auto& component) { return component.get() == binding.component; });
		if (!present) binding.component = nullptr;
	}
}

void EntityState::capturePose(std::vector<uint32_t>& words) const {
	const WorldVector3& position = m_object->getWorldPosition();
	for (int axis = 0; axis < 3; axis++) {
		if (!limits::within(position[axis], limits::kPosition)) continue;
		const int64_t steps = std::llround(position[axis] * kPositionSteps) + kLowBias;
		const auto raw = static_cast<uint64_t>(steps);
		words[axis * 2] = static_cast<uint32_t>(raw & ((1u << kLowBits) - 1u));
		words[axis * 2 + 1] = static_cast<uint32_t>(raw >> kLowBits);
	}
	const Quaternion& rotation = m_object->getWorldRotation();
	if (std::isfinite(rotation.x + rotation.y + rotation.z + rotation.w)) {
		words[6] = net::packRotation(rotation);
	}
	const Vector3& scale = m_object->getScale();
	for (int axis = 0; axis < 3; axis++) {
		if (limits::within(scale[axis], limits::kScale)) {
			net::packFloat(scale[axis], words[7 + axis]);
		}
	}
}

bool EntityState::decodePose(const std::vector<uint32_t>& words, NetPose& out) {
	for (int axis = 0; axis < 3; axis++) {
		const uint64_t raw =
				(static_cast<uint64_t>(words[axis * 2 + 1]) << kLowBits) | words[axis * 2];
		// The high word sheds the top 12 bits of the sign; restore them.
		const int64_t steps = static_cast<int64_t>(raw << 12) >> 12;
		out.position[axis] = static_cast<double>(steps - kLowBias) / kPositionSteps;
		if (!limits::within(out.position[axis], limits::kPosition)) return false;
	}
	if (!net::unpackRotation(words[6], out.rotation)) return false;
	for (int axis = 0; axis < 3; axis++) {
		if (!net::unpackFloat(words[7 + axis], out.scale[axis]) ||
				!limits::within(out.scale[axis], limits::kScale)) {
			return false;
		}
	}
	return true;
}

void EntityState::capture(std::vector<uint32_t>& words) {
	if (words.empty()) {
		words.assign(m_bits.size(), 0);
		// Stand-ins for values that are non-finite from the very start.
		words[6] = net::packRotation(Quaternion(1.0f, 0.0f, 0.0f, 0.0f));
	}
	refreshBindings();
	capturePose(words);
	for (const Binding& binding : m_bindings) {
		if (binding.component != nullptr) {
			binding.codec->capture(*binding.component, words.data() + binding.firstWord);
		}
	}
}

bool EntityState::applyFields(
		const std::vector<uint32_t>& words, const std::vector<bool>& changed) {
	const std::weak_ptr<const bool> alive = m_alive;
	for (size_t index = 0; index < m_bindings.size(); index++) {
		refreshBindings();
		const Binding binding = m_bindings[index];
		const auto first = changed.begin() + static_cast<std::ptrdiff_t>(binding.firstWord);
		const auto last = first + static_cast<std::ptrdiff_t>(binding.codec->bits.size());
		if (binding.component == nullptr || std::find(first, last, true) == last) continue;
		try {
			if (!binding.codec->apply(*binding.component, words.data() + binding.firstWord)) {
				return false;
			}
		} catch (const std::exception&) {
			return false;  // the setter of the component refuses the value
		}
		if (alive.expired()) return true;  // the setter removed the object, and this state with it
	}
	return true;
}

}  // namespace bird
