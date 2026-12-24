#ifndef BIRD_NETWORK_REPLICATION_NETWORKINPUTCOMPONENT_H
#define BIRD_NETWORK_REPLICATION_NETWORKINPUTCOMPONENT_H

#include <array>
#include <cstdint>

#include "../../scene/components/Component.h"
#include "../wire/BitBuffer.h"

namespace bird {

/** One step's input of one player, encoded. */
struct NetInput {
	static constexpr size_t kMaxBytes = 32;
	std::array<uint8_t, kMaxBytes> bytes{};
	uint16_t bitCount = 0;

	bool operator==(const NetInput& other) const {
		return bitCount == other.bitCount && bytes == other.bytes;
	}
};

/**
 * A component that steers its spawned object with the input of the player who
 * owns that object. Derive from PlayerInputComponent instead of this untyped base.
 */
class NetworkInputSource {
   public:
	virtual ~NetworkInputSource() = default;

	/** False for a component that could take input but does not. */
	virtual bool _takesInput() const {
		return true;
	}
	/**
	 * Writes the current input. Runs once per fixed step, on the owner's machine.
	 * @return False when there is none, which skips the step.
	 */
	virtual bool _sample(BitWriter& writer) = 0;
	/** Decodes an input and simulates it. @return False when it is malformed. */
	virtual bool _apply(BitReader& reader, float fixedDelta) = 0;

	/**
	 * True while the owner's machine repeats past steps to absorb a correction
	 * from the host. Sounds and effects must not start then.
	 */
	bool isReplaying() const {
		return m_replaying;
	}
	void _setReplaying(bool replaying) {
		m_replaying = replaying;
	}

   private:
	bool m_replaying = false;
};

/**
 * Typed player input. Add a derived component to a prefab and spawn that
 * prefab with the player's peer id as its owner.
 *
 * When the object also has a CharacterControllerComponent or a dynamic
 * RigidBodyComponent, such as a vehicle, the owner's machine predicts it: input
 * acts at once, and the host's result later corrects any difference. Without
 * either, the owner sees the host's result after a round trip.
 *
 * @tparam Input Default-constructible, with `void write(BitWriter&) const` and
 *         `bool read(BitReader&)`. read() handles data from strangers: it must
 *         return false for any value that write() cannot produce.
 */
template <typename Input>
class PlayerInputComponent : public Component, public NetworkInputSource {
   public:
	void init() override {}
	void deinit() override {}

	bool _sample(BitWriter& writer) final {
		sampleInput().write(writer);
		return true;
	}
	bool _apply(BitReader& reader, float fixedDelta) final {
		Input input;
		if (!input.read(reader)) return false;
		simulate(input, fixedDelta);
		return true;
	}

   protected:
	/** Reads the local player's devices. */
	virtual Input sampleInput() = 0;

	/**
	 * Acts on one step's input, for example by setting the character's move
	 * velocity. Runs before physics, on the host and on the owner's machine.
	 * For a prediction to hold, the result may depend only on the input, the
	 * character or body (its pose, velocities, and vehicle), and the object's
	 * rotation. Forces must be applied anew in every step. Usually called once per step, but
	 * the host occasionally calls it twice, or not at all, to absorb jitter.
	 */
	virtual void simulate(const Input& input, float fixedDelta) = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_NETWORKINPUTCOMPONENT_H
