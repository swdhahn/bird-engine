#ifndef BIRD_VEHICLECOMPONENT_H
#define BIRD_VEHICLECOMPONENT_H

#include <cstddef>
#include <memory>
#include <vector>

#include "../scene/components/Component.h"
#include "../util/Math.h"
#include "BodyState.h"

namespace bird {

class PhysicsWorld;
class RigidBodyComponent;

/** One wheel. The front of a vehicle is -Z, its right side +X. */
struct VehicleWheel {
	/** Centre of the wheel at rest, relative to the object (m). */
	Vector3 position{0.0f};
	float radius = 0.35f;
	float width = 0.2f;
	/** How far the wheel can move up and down in total (m). */
	float suspensionTravel = 0.2f;
	/** Oscillations per second; higher is harder. */
	float suspensionHz = 1.5f;
	/** 0 keeps bouncing, 1 settles without bouncing. */
	float suspensionDamping = 0.5f;
	/** Largest steering angle; 0 for a wheel that does not steer. */
	float maxSteerDegrees = 0.0f;
	/** Whether the engine turns this wheel. */
	bool driven = false;
	/** Strength of the brake pedal and of the hand brake on this wheel (N*m). */
	float brakeTorque = 1500.0f;
	float handBrakeTorque = 0.0f;
	/** Multiplies the grip of the tire. */
	float grip = 1.0f;
};

struct VehicleSettings {
	/** Most torque the engine delivers (N*m). */
	float engineTorque = 500.0f;
	float minRpm = 1000.0f;
	float maxRpm = 6000.0f;
	/** The vehicle never leans farther than this; 180 allows it to roll over. */
	float maxTiltDegrees = 60.0f;
	/** Resists leaning in curves (N/m); 0 for none. */
	float antiRollStiffness = 1000.0f;
};

/**
 * Turns the dynamic RigidBodyComponent of the same object into a wheeled
 * vehicle with an engine, an automatic transmission, suspension, brakes, and
 * steering. The wheels are not bodies: each step casts them onto the ground.
 *
 * @code
 * auto vehicle = _own_mk<VehicleComponent>();
 * VehicleWheel wheel;
 * wheel.driven = true;
 * wheel.maxSteerDegrees = 35.0f;
 * wheel.position = Vector3(-0.9f, -0.3f, -1.4f);	 // front left
 * vehicle->addWheel(wheel);
 * ...
 * vehicle->setControls(1.0f, 0.2f);	 // every step, as the player steers
 * @endcode
 *
 * In a multiplayer session the owner's machine predicts the vehicle when the
 * object also has a player input component. Other players' machines show it
 * where the host says, and derive the turning of the wheels from its motion.
 */
class VehicleComponent : public Component {
   public:
	static constexpr size_t kMaxWheels = 16;

	/** @throws std::invalid_argument for a setting out of range. */
	explicit VehicleComponent(const VehicleSettings& settings = {});
	~VehicleComponent() override;

	void init() override {}
	void deinit() override {}
	/** @throws std::logic_error without wheels, or without a RigidBodyComponent beside it. */
	void _init() override;
	void _deinit() override;

	const VehicleSettings& getSettings() const { return m_settings; }

	/**
	 * Adds a wheel, before the object enters a scene. Add them in pairs, left
	 * then right: a pair shares an axle, a differential, and an anti-roll bar.
	 * @throws std::invalid_argument for a value out of range.
	 * @throws std::length_error beyond kMaxWheels.
	 * @throws std::logic_error inside a scene.
	 */
	void addWheel(const VehicleWheel& wheel);
	int getWheelCount() const { return static_cast<int>(m_wheels.size()); }
	/** @throws std::out_of_range for an unknown wheel (as all wheel queries do). */
	const VehicleWheel& getWheel(int index) const;

	/**
	 * What the driver does, until changed. Values out of range are clamped.
	 * @param throttle 1 full speed ahead, -1 full speed back. Against the
	 *                 direction of travel, this brakes first.
	 * @param steering 1 fully right, -1 fully left.
	 * @param brake 0 to 1.
	 * @param handBrake 0 to 1.
	 * @throws std::invalid_argument for a non-finite value.
	 */
	void setControls(
			float throttle, float steering, float brake = 0.0f, float handBrake = 0.0f);
	float getThrottle() const { return m_throttle; }
	float getSteering() const { return m_steering; }

	/** Speed towards the front (m/s); negative in reverse. */
	float getForwardSpeed() const;
	/** 0 while the vehicle is not simulated here. */
	float getEngineRpm() const;
	/** -1 reverse, 0 neutral, 1 and higher forward. */
	int getGear() const;

	/** Whether the wheel touches the ground; false while not simulated here. */
	bool isWheelOnGround(int index) const;
	/** Centre of the wheel now, relative to the object. */
	Vector3 getWheelPosition(int index) const;
	/** Steering and turning of the wheel, relative to the object. Its axle is X. */
	Quaternion getWheelRotation(int index) const;
	/** Where to draw the wheel in this frame. */
	WorldVector3 getWheelWorldPosition(int index) const;
	/** How to draw the wheel in this frame. */
	Quaternion getWheelWorldRotation(int index) const;

	// ---- engine-internal ----
	/** Passes the controls on, before each step. */
	void _preStep();
	/** The body is about to vanish, and the constraint with it. */
	void _detach();
	/** The world is being destroyed. */
	void _forgetWorld();
	/** Steering as the host shares it, for vehicles not simulated here. */
	void _setShownSteering(float steering) { m_shownSteering = steering; }
	/** Appends what the solver remembers of the vehicle. Nothing while not simulated. */
	std::optional<DriveState> _saveDrive() const;
	/** @param drive Ignored unless it describes this many wheels. */
	void _restoreDrive(const DriveState& drive);
	struct Native;
	Native* _native() const { return m_native.get(); }

   private:
	size_t checkedIndex(int index) const;
	RigidBodyComponent* findBody() const;
	/** Creates the constraint once the body exists. */
	void attach();
	/** Turns the wheels of a vehicle that the host moves. */
	void showMotion();

	VehicleSettings m_settings;
	std::vector<VehicleWheel> m_wheels;
	PhysicsWorld* m_world = nullptr;
	RigidBodyComponent* m_body = nullptr;
	std::unique_ptr<Native> m_native;
	float m_throttle = 0.0f;
	float m_steering = 0.0f;
	float m_brake = 0.0f;
	float m_handBrake = 0.0f;
	float m_shownSteering = 0.0f;
	/** Distance travelled ahead, while not simulated here (m). */
	double m_shownDistance = 0.0;
	WorldVector3 m_lastPosition{0.0};
	bool m_placed = false;
};

}  // namespace bird

#endif	// !BIRD_VEHICLECOMPONENT_H
