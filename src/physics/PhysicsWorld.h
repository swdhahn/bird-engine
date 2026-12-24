#ifndef BIRD_PHYSICSWORLD_H
#define BIRD_PHYSICSWORLD_H

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "../util/Math.h"
#include "CollisionShape.h"
#include "Joint.h"
#include "PhysicsLayers.h"

namespace bird {

class Component;
class DebugDrawList;
class PhysicsServer;
class CharacterControllerComponent;
class RigidBodyComponent;
class WorldObject;
struct PhysicsWorldImpl;

struct PhysicsWorldSettings {
	uint32_t maxBodies = 65536;
	uint32_t maxBodyPairs = 65536;
	uint32_t maxContactConstraints = 10240;
	Vector3 gravity{0.0f, -9.81f, 0.0f};
};

struct RaycastHit {
	/** The rigid body hit, or nullptr when the hit is a character. */
	RigidBodyComponent* body = nullptr;
	/** The object hit (a rigid body's or a character controller's). */
	WorldObject* object = nullptr;
	WorldVector3 point{0.0};
	/** Surface normal at the hit, facing the ray origin. */
	Vector3 normal{0.0f};
	float distance = 0.0f;
};

struct ShapeCastHit {
	/** The rigid body hit, or nullptr when the hit is a character. */
	RigidBodyComponent* body = nullptr;
	/** The object hit (a rigid body's or a character controller's). */
	WorldObject* object = nullptr;
	/** Contact point on the hit body. */
	WorldVector3 point{0.0};
	/** Normal pointing from the hit body towards the cast shape. */
	Vector3 normal{0.0f};
	/** Fraction of the sweep travelled before contact, in [0, 1]. */
	float fraction = 0.0f;
};

/** What PhysicsWorld::debugDraw() draws. */
struct PhysicsDebugSettings {
	/** Wireframe of every body's shape (characters included). */
	bool shapes = true;
	/** Colour shapes by awake (random per island) / asleep instead of by
	 * motion type (static grey, kinematic green, dynamic per body). */
	bool colorBySleep = false;
	bool boundingBoxes = false;
	/** Linear and angular velocity vectors of moving bodies. */
	bool velocities = false;
	bool centersOfMass = false;
	/** Ground contact normal under each supported character (yellow). */
	bool characterGround = true;
};

/**
 * One independent rigid-body simulation (a Jolt PhysicsSystem).
 *
 * Scenes own worlds (see Scene::getPhysicsWorld); RigidBodyComponents join
 * the world of their scene. step() runs one fixed step:
 *   1. pre-sync: objects the game moved are pushed to their bodies
 *      (teleport for static and dynamic bodies, MoveKinematic for kinematic),
 *      then character controllers move and write their position back;
 *   2. the Jolt update, on the server's worker threads;
 *   3. post-sync: active dynamic bodies write their pose back to their
 *      objects (O(active bodies));
 *   4. contact and trigger events are delivered on the calling thread.
 *
 * Every method must be called from the main thread, outside step().
 */
class PhysicsWorld {
   public:
	/** Registers with the server, which then steps this world. */
	explicit PhysicsWorld(PhysicsServer& server, const PhysicsWorldSettings& settings = {});
	/** Destroys remaining bodies' Jolt state; their components detach. */
	~PhysicsWorld();

	PhysicsWorld(const PhysicsWorld&) = delete;
	PhysicsWorld& operator=(const PhysicsWorld&) = delete;

	/** @throws std::invalid_argument unless fixedDelta is positive. */
	void step(float fixedDelta);

	void setGravity(const Vector3& gravity);
	Vector3 getGravity() const;

	/** Rigid bodies in this world (characters not included). */
	size_t getBodyCount() const;
	/** Character controllers in this world. */
	size_t getCharacterCount() const;
	/** Bodies currently awake (simulated). */
	size_t getActiveBodyCount() const;

	/**
	 * Closest hit along a ray.
	 * @param direction Ray direction (normalized internally).
	 * @param maxDistance Ray length.
	 * @param mask Layers to test against.
	 * @param ignore Optional RigidBodyComponent or CharacterControllerComponent
	 *        to skip (such as the caster's own).
	 * @throws std::invalid_argument for a zero direction or non-positive length.
	 */
	std::optional<RaycastHit> raycast(const WorldVector3& origin, const Vector3& direction,
			float maxDistance, PhysicsLayerMask mask = kAllPhysicsLayers,
			const Component* ignore = nullptr) const;

	/** Every hit along a ray (one per body), nearest first. */
	std::vector<RaycastHit> raycastAll(const WorldVector3& origin, const Vector3& direction,
			float maxDistance, PhysicsLayerMask mask = kAllPhysicsLayers,
			const Component* ignore = nullptr) const;

	/**
	 * Sweeps a shape from `from` to `to` (keeping `rotation`) and reports the
	 * first body it would touch.
	 * @throws std::invalid_argument for an empty shape.
	 */
	std::optional<ShapeCastHit> shapeCast(const CollisionShape& shape, const WorldVector3& from,
			const Quaternion& rotation, const WorldVector3& to,
			PhysicsLayerMask mask = kAllPhysicsLayers, const Component* ignore = nullptr) const;

	/**
	 * Rigid bodies overlapping a shape placed at position/rotation (each
	 * once; characters are not reported).
	 * @throws std::invalid_argument for an empty shape.
	 */
	std::vector<RigidBodyComponent*> overlap(const CollisionShape& shape,
			const WorldVector3& position, const Quaternion& rotation,
			PhysicsLayerMask mask = kAllPhysicsLayers, const Component* ignore = nullptr) const;

	/**
	 * Appends wireframes of this world to a debug line list (typically
	 * GraphicsPipeline::getDebugDraw()). Static bodies go into a cached layer
	 * rebuilt only when static geometry or the settings change, so large
	 * levels cost nothing per frame; moving bodies are drawn every call.
	 * Convex shapes use level of detail by distance to cameraPosition. Does
	 * nothing when Jolt was built without its debug renderer.
	 */
	void debugDraw(DebugDrawList& out, const PhysicsDebugSettings& settings = {},
			const WorldVector3& cameraPosition = WorldVector3(0.0)) const;

	// ---- joints (b == nullptr joins body a to the world) ----
	// Anchors and axes are world space, taken at creation. All throw
	// std::invalid_argument when a body is missing or not in this world,
	// a == b, or an axis is zero.

	/** Locks the bodies' current relative pose. */
	Joint* createFixedJoint(RigidBodyComponent* a, RigidBodyComponent* b);
	/** Ball-and-socket at anchor. */
	Joint* createPointJoint(
			RigidBodyComponent* a, RigidBodyComponent* b, const WorldVector3& anchor);
	/** Rotation about axis through anchor, optionally limited (radians). */
	Joint* createHingeJoint(RigidBodyComponent* a, RigidBodyComponent* b,
			const WorldVector3& anchor, const Vector3& axis, float minAngle = -3.14159265f,
			float maxAngle = 3.14159265f);
	/** Translation along axis only, optionally limited (metres from start). */
	Joint* createSliderJoint(RigidBodyComponent* a, RigidBodyComponent* b, const Vector3& axis,
							 float minDistance = -1e30f, float maxDistance = 1e30f);
	/**
	 * Keeps anchorA (on a) and anchorB (on b) between minDistance and
	 * maxDistance (negative: the current distance); springHz > 0 makes the
	 * limits soft (a spring), 0 rigid (a rope or rod).
	 */
	Joint* createDistanceJoint(RigidBodyComponent* a, RigidBodyComponent* b,
			const WorldVector3& anchorA, const WorldVector3& anchorB, float minDistance = -1.0f,
			float maxDistance = -1.0f, float springHz = 0.0f);
	/** Removes a joint now (the handle becomes invalid). */
	void destroyJoint(Joint* joint);
	size_t getJointCount() const;

	// ---- render interpolation ----
	/**
	 * Poses bodies and characters moved by the last step between their
	 * previous and current pose (alpha in [0, 1]) by overriding their
	 * transform matrices. Logic positions are untouched. The Application
	 * calls this after processScene with FixedStepClock::getAlpha().
	 */
	void interpolate(float alpha);
	/**
	 * Sets how far getInterpolatedPosition() blends from the previous pose (0)
	 * to the current one (1), without posing anything. The Application calls
	 * this between the steps and the scripts of a frame, so that scripts never
	 * pair new poses with the alpha of the frame before.
	 */
	void setInterpolationAlpha(float alpha);
	/** The alpha last set or passed to interpolate() (1 before any). */
	float getInterpolationAlpha() const;

	/**
	 * Engine-internal: moves what queries hit of a RigidBodyComponent or
	 * CharacterControllerComponent, and nothing else. Undo before the next
	 * step by calling this again with the values received.
	 * @param position In: where to. Out: where from. Likewise `rotation`,
	 *        which characters ignore.
	 * @throws std::logic_error during step().
	 */
	void _displace(const Component& collider, WorldVector3& position, Quaternion& rotation);

	/** Engine-internal. */
	PhysicsWorldImpl& _impl() { return *m_impl; }
	void _addBody(RigidBodyComponent* body);
	/** A static body moved or changed shape: rebuild cached static wireframes. */
	void _staticGeometryChanged();
	/// Suppresses contact-end and trigger-exit events from later removals;
	/// called by the owning scene before the scene tears its children down.
	void _beginTeardown();
	/**
	 * Unregisters a body. With notify, partners receive end events first
	 * (explicit removal); destructor cleanup passes false, because partner
	 * objects may be mid-destruction.
	 */
	void _removeBody(RigidBodyComponent* body, bool notify = true);
	/** As _removeBody, for a character controller. */
	void _removeCharacter(CharacterControllerComponent* character, bool notify = true);

   private:
	void dispatchContacts();

	PhysicsServer& m_server;
	std::unique_ptr<PhysicsWorldImpl> m_impl;
	bool m_stepping = false;
};

}  // namespace bird

#endif	// !BIRD_PHYSICSWORLD_H
