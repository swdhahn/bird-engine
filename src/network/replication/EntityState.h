#ifndef BIRD_NETWORK_REPLICATION_ENTITYSTATE_H
#define BIRD_NETWORK_REPLICATION_ENTITYSTATE_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../util/Math.h"
#include "NetField.h"

namespace bird {

class WorldObject;

/** World transform of a replicated object. */
struct NetPose {
	WorldVector3 position{0.0};
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	Vector3 scale{1.0f};
};

/**
 * The replicated state of one object as a flat list of words: its transform,
 * then every field its components registered as replicated().
 *
 * Both machines build the list from the same prefab, so words need no names on
 * the wire; layoutHash() reveals prefabs or registrations that differ.
 */
class EntityState {
   public:
	/** Leading words that hold the transform. */
	static constexpr size_t kPoseWords = 10;
	/** Largest state, so that every update fits one datagram. */
	static constexpr size_t kMaxBits = 8000;

	/**
	 * @param object Freshly instantiated, before init() can alter its components.
	 * @throws std::length_error when the state exceeds kMaxBits.
	 */
	explicit EntityState(WorldObject& object);

	WorldObject& object() const {
		return *m_object;
	}
	/** Significant bits of each word. */
	const std::vector<uint8_t>& bits() const {
		return m_bits;
	}
	uint32_t layoutHash() const {
		return m_hash;
	}

	/**
	 * Reads the object into `words`. Non-finite values, a transform beyond
	 * Limits.h, and fields of removed components keep their previous words.
	 */
	void capture(std::vector<uint32_t>& words);

	/**
	 * Sets every field that has a word marked in `changed`. The transform is
	 * left to the caller, which interpolates it. Setters may run game code that
	 * removes the object; this state is then gone when the call returns.
	 * @return False when a word is invalid, or a component refuses its value by an exception.
	 */
	bool applyFields(const std::vector<uint32_t>& words, const std::vector<bool>& changed);

	/** @return False when a word is invalid. */
	static bool decodePose(const std::vector<uint32_t>& words, NetPose& out);

   private:
	struct Binding {
		Component* component = nullptr;	 // null once removed
		std::shared_ptr<const NetFieldCodec> codec;
		size_t firstWord = 0;
	};

	void capturePose(std::vector<uint32_t>& words) const;
	/** Forgets components that no longer exist. */
	void refreshBindings();

	/** Ends with this object; game code called by applyFields() can bring that about. */
	std::shared_ptr<const bool> m_alive = std::make_shared<const bool>(true);
	WorldObject* m_object;
	std::vector<Binding> m_bindings;
	std::vector<uint8_t> m_bits;
	uint32_t m_hash = 2166136261u;
	uint32_t m_componentRevision = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_ENTITYSTATE_H
