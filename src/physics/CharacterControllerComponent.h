#ifndef BIRD_CHARACTERCONTROLLERCOMPONENT_H
#define BIRD_CHARACTERCONTROLLERCOMPONENT_H

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "../scene/components/Component.h"
#include "CollisionShape.h"
#include "ContactEvent.h"
#include "PhysicsLayers.h"

namespace bird {

class PhysicsWorld;
class RigidBodyComponent;

/** Everything that decides how a character continues, for prediction and replays. */
struct CharacterState {
	WorldVector3 position{0.0};
	/** Of the object; the capsule itself never tilts. */
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	Vector3 velocity{0.0f};
	Vector3 knockback{0.0f};
};

/** Where the character stands after the last step. */
enum class GroundState : uint8_t {
	/** Standing on walkable ground. */
	OnGround,
	/** Touching ground too steep to climb (steeper than maxSlopeDegrees). */
	OnSteepGround,
	/** Touching something that does not support it (it will fall). */
	NotSupported,
	/** Touching nothing. */
	InAir
};

struct CharacterSettings {
	/** Total capsule height, feet to head, in metres. */
	float height = 1.8f;
	float radius = 0.3f;
	/**
	 * Optional custom shape whose origin is the object's position (the feet
	 * for the default capsule). When set, height and radius are ignored.
	 */
	CollisionShape shape;
	/** Steepest walkable slope, in degrees. */
	float maxSlopeDegrees = 50.0f;
	/** Tallest step (stair) walked up without jumping, in metres; 0 disables. */
	float stepHeight = 0.4f;
	/** How far the character snaps down to stay on descending ground; 0 disables. */
	float stickToFloorDistance = 0.5f;
	/** Mass in kg, used when dynamic bodies push the character. */
	float mass = 70.0f;
	/** Largest force (N) the character applies when pushing dynamic bodies. */
	float pushStrength = 100.0f;
	float gravityFactor = 1.0f;
	/**
	 * How fast knockback (addImpulse) fades, per second, on the ground
	 * (friction) and in the air (drag). Higher stops sooner.
	 */
	float knockbackGroundDamping = 8.0f;
	float knockbackAirDamping = 0.5f;
	PhysicsLayerMask layers = 0x01;	 // layer 0
	PhysicsLayerMask mask = kAllPhysicsLayers;
};

/**
 * A player or NPC controller: a capsule swept through the world rather than
 * simulated, so it walks up stairs and slopes, sticks to descending ground,
 * stops at walls and steep slopes, and never tips over. Built on Jolt's
 * CharacterVirtual.
 *
 * The object's position is the character's feet; the capsule stays upright
 * whatever the object's rotation. Each physics step the controller applies
 * gravity, the move velocity and any requested jump, moves, and writes the
 * new position back to the object. Moving the object yourself teleports it.
 *
 * Contacts: when the character starts or stops touching a rigid body or
 * another character, both sides receive onContactBegin / onContactEnd (a
 * character's ContactEvent has selfCharacter set and self == nullptr);
 * entering or leaving a sensor sends onTriggerEnter / onTriggerExit to both
 * the character and the sensor. Events reach the callbacks below and every
 * ScriptComponent on the object, on the main thread after the step.
 *
 * The character pushes dynamic bodies (up to pushStrength) and an inner
 * kinematic body lets falling bodies, other bodies and raycasts hit it
 * (RaycastHit::object is the character's object).
 *
 * Call the movement methods from ProcessScript::physicsProcess or process;
 * the move velocity persists until changed.
 */
class CharacterControllerComponent : public Component {
   public:
	/**
	 * @throws std::invalid_argument for a non-positive height or radius
	 *         (height must exceed 2 * radius), a triangle-mesh shape, or a
	 *         negative mass, strength, step height or slope.
	 */
	explicit CharacterControllerComponent(const CharacterSettings& settings = {});
	~CharacterControllerComponent() override;

	void init() override {}
	void deinit() override {}
	void _init() override;
	void _deinit() override;

	bool isInWorld() const { return m_world != nullptr; }
	PhysicsWorld* getWorld() const { return m_world; }
	const CharacterSettings& getSettings() const { return m_settings; }

	/**
	 * False lets another authority, such as a multiplayer host, place the
	 * object: the character then neither falls nor walks, but still blocks
	 * bodies. Its velocity and ground state are not updated meanwhile.
	 */
	void setSimulated(bool simulated) { m_simulated = simulated; }
	bool isSimulated() const { return m_simulated; }

	/**
	 * Desired horizontal velocity in world space (m/s). The vertical part
	 * is ignored: gravity and jumps own it. Kept until changed.
	 */
	void setMoveVelocity(const Vector3& velocity);
	const Vector3& getMoveVelocity() const { return m_moveVelocity; }

	/**
	 * Requests a jump at the next step.
	 * @param speed Upward launch speed in m/s.
	 * @return false (and no jump) unless the character is on walkable ground.
	 */
	bool jump(float speed);

	/** Actual velocity after the last step. @throws std::logic_error outside a world. */
	Vector3 getVelocity() const;
	/**
	 * Overrides the full velocity for the next step (launch pads, scripted
	 * moves). Clears any knockback in progress.
	 */
	void setVelocity(const Vector3& velocity);

	/**
	 * Applies an impulse in N*s (velocity change = impulse / mass) on the
	 * next step: a hit, an explosion, a shove. Unlike setVelocity, the
	 * horizontal part persists and fades with knockbackGroundDamping or
	 * knockbackAirDamping, adding to the move velocity instead of
	 * replacing it; walls absorb it. The upward part launches the
	 * character off the ground.
	 * @throws std::invalid_argument when any component is not finite.
	 */
	void addImpulse(const Vector3& impulse);
	/** Horizontal knockback velocity still in effect (m/s). */
	const Vector3& getKnockbackVelocity() const { return m_knockback; }
	/** Cancels knockback immediately (a grab, a stun lock). */
	void clearKnockback();

	/**
	 * Resizes the capsule, keeping the feet in place and preserving
	 * velocity, grounding and contacts. Fails (and keeps the old shape)
	 * when the new capsule would penetrate geometry: standing up under a
	 * ledge after a slide returns false until there is room.
	 * A custom CharacterSettings::shape is replaced by the capsule.
	 * @return true when applied.
	 * @throws std::invalid_argument unless radius > 0 and height > 2 * radius.
	 */
	bool setCapsule(float height, float radius);
	/** setCapsule with the current radius. */
	bool setHeight(float height);
	/** setCapsule with the current height. */
	bool setRadius(float radius);
	float getHeight() const { return m_settings.height; }
	float getRadius() const { return m_settings.radius; }

	/** @throws std::logic_error outside a world (for all ground queries). */
	GroundState getGroundState() const;
	bool isOnGround() const;
	/** Normal of the ground touched (zero in the air). */
	Vector3 getGroundNormal() const;
	/** The rigid body stood on, or nullptr (static geometry counts). */
	RigidBodyComponent* getGroundBody() const;
	/** Rigid bodies actually collided with during the last step, each once. */
	std::vector<RigidBodyComponent*> getTouchingBodies() const;

	/**
	 * Feet position blended between the last two steps by the world's
	 * interpolation alpha: follow this with a camera for smooth motion.
	 * Includes the glide after a multiplayer correction.
	 */
	WorldVector3 getInterpolatedPosition() const;

	/** Moves the object and the character immediately (no sweep). */
	void teleport(const WorldVector3& position);

	/** The state between two steps. @throws std::logic_error outside a world. */
	BIRD_NO_EXPORT CharacterState saveState() const;
	/**
	 * Returns to a saved state. Requested jumps and impulses are dropped; the
	 * move velocity stays. @throws std::logic_error outside a world.
	 */
	BIRD_NO_EXPORT void restoreState(const CharacterState& state);

	using ContactCallback = std::function<void(const ContactEvent&)>;
	CharacterControllerComponent& setOnContactBegin(ContactCallback callback);
	CharacterControllerComponent& setOnContactEnd(ContactCallback callback);
	CharacterControllerComponent& setOnTriggerEnter(ContactCallback callback);
	CharacterControllerComponent& setOnTriggerExit(ContactCallback callback);

	// ---- engine-internal (PhysicsWorld) ----
	/** Moves the character for one step and writes the result back. */
	void _step(float fixedDelta);
	/** Repeats a past step: like _step(), but without contact events. */
	void _resimulate(float fixedDelta);
	/** Draws the character beside its true position. */
	void _setVisualOffset(const WorldVector3& offset) { m_visualOffset = offset; }
	/** Draws the object between its last two steps, unless the game moved it since. */
	void _interpolate();
	/** The world is being destroyed: release Jolt state while it still exists. */
	void _forgetWorld();
	uint32_t _innerBodyId() const;
	std::vector<ContactCallback> _receivers(ContactEventKind kind) const;
	/** Called by the world's character contact listener during _step. */
	void _recordTouch(uint32_t otherId, bool sensor, bool otherIsCharacter,
			const WorldVector3& point, const Vector3& normal);
	size_t _index() const { return m_index; }
	void _setIndex(size_t index) { m_index = index; }

	struct Native;

   private:
	void requireWorld(const char* what) const;
	/** Moves the character for one step and collects what it touched. */
	void advance(float fixedDelta);
	/** @param notify Send end events to partners (false from the destructor). */
	void destroyCharacter(bool notify);
	/** Turns this step's touches into begin/end records for the world. */
	void diffTouches();

	CharacterSettings m_settings;
	std::unique_ptr<Native> m_native;
	PhysicsWorld* m_world = nullptr;
	size_t m_index = 0;
	Vector3 m_moveVelocity{0.0f};
	float m_jumpSpeed = 0.0f;
	bool m_jumpRequested = false;
	bool m_simulated = true;
	bool m_hasVelocityOverride = false;
	/** Impulse velocity change waiting for the next step. */
	Vector3 m_pendingImpulse{0.0f};
	/** Horizontal knockback velocity, decaying each step. */
	Vector3 m_knockback{0.0f};
	Vector3 m_velocityOverride{0.0f};
	uint64_t m_syncedRevision = 0;
	WorldVector3 m_previousPosition{0.0};
	WorldVector3 m_visualOffset{0.0};
	ContactCallback m_onContactBegin;
	ContactCallback m_onContactEnd;
	ContactCallback m_onTriggerEnter;
	ContactCallback m_onTriggerExit;
};

}  // namespace bird

#endif	// !BIRD_CHARACTERCONTROLLERCOMPONENT_H
