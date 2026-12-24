#ifndef BIRD_NETWORK_REPLICATION_PREDICTEDBODY_H
#define BIRD_NETWORK_REPLICATION_PREDICTEDBODY_H

#include <cstddef>
#include <memory>
#include <variant>

#include "../../physics/BodyState.h"
#include "../../physics/CharacterControllerComponent.h"
#include "../../util/Math.h"

namespace bird {

class BitReader;
class BitWriter;
class RigidBodyComponent;
class WorldObject;

/** The state of a predicted object between two steps; empty before the first. */
using PredictedState = std::variant<std::monostate, CharacterState, BodyState>;

/** Writes a state for the owner's machine, without BodyState::memory. */
void writeState(BitWriter& writer, const PredictedState& state);

/**
 * Reads a state from the host.
 * @return False for data that writeState() cannot have produced.
 */
bool readState(BitReader& reader, PredictedState& state);

/** Where a corrected object is drawn beside its true pose. */
struct VisualOffset {
	WorldVector3 position{0.0};
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

/**
 * What a machine must be able to do with an object in order to predict it:
 * save its state, return to an earlier one, and repeat steps from there.
 */
class PredictedBody {
   public:
	/**
	 * Finds what moves an object: its character, or else its dynamic body with
	 * the vehicle upon it.
	 * @return Null when the object has neither in a physics world.
	 */
	static std::unique_ptr<PredictedBody> of(WorldObject& object);

	virtual ~PredictedBody() = default;

	virtual PredictedState save() const = 0;

	/** Whether two states are close enough to need no correction. */
	virtual bool agrees(
			const PredictedState& predicted, const PredictedState& truth) const = 0;

	/**
	 * Returns to the host's state and prepares to repeat later steps.
	 * @param predicted This machine's state after the same step, or empty.
	 * @param steps How many steps will be repeated.
	 */
	virtual void beginReplay(const PredictedState& truth, const PredictedState& predicted,
			size_t steps, float fixedDelta) = 0;
	virtual void repeatStep(float fixedDelta) = 0;
	virtual void endReplay() = 0;

	/** The pose drawn in this frame. */
	virtual VisualOffset shown() const = 0;
	virtual void setVisualOffset(const VisualOffset& offset) = 0;

	/** The player has fallen silent: stop doing what the last input said. */
	virtual void release() = 0;
};

/** Whether PredictedBody::of() will find something once the object is in a scene. */
bool isPredictable(WorldObject& object);

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_PREDICTEDBODY_H
