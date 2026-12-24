#include "VehicleComponent.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <stdexcept>
#include <string>

#include "../scene/WorldObject.h"
#include "PhysicsInternal.h"
#include "PhysicsWorld.h"
#include "RigidBodyComponent.h"

namespace bird {
namespace {

/** Length of a fully compressed suspension, inside the body (m). */
constexpr float kShortestSuspension = 0.3f;
/** Below this speed, a throttle the other way changes direction instead of braking (m/s). */
constexpr float kReversingSpeed = 0.5f;
/** Above this turning speed, the sent state cannot be genuine (rad/s). */
constexpr float kMaxWheelSpeed = 10000.0f;
const Vector3 kFront(0.0f, 0.0f, -1.0f);

bool positive(float value) {
	return std::isfinite(value) && value > 0.0f;
}

bool notNegative(float value) {
	return std::isfinite(value) && value >= 0.0f;
}

void validate(const VehicleSettings& settings) {
	if (!notNegative(settings.engineTorque) || !positive(settings.minRpm) ||
			!std::isfinite(settings.maxRpm) || settings.maxRpm <= settings.minRpm ||
			!positive(settings.maxTiltDegrees) || settings.maxTiltDegrees > 180.0f ||
			!notNegative(settings.antiRollStiffness)) {
		throw std::invalid_argument("VehicleComponent: a setting is out of range");
	}
}

void validate(const VehicleWheel& wheel) {
	if (!std::isfinite(wheel.position.x + wheel.position.y + wheel.position.z) ||
			!positive(wheel.radius) || !positive(wheel.width) ||
			!positive(wheel.suspensionTravel) || !positive(wheel.suspensionHz) ||
			!notNegative(wheel.suspensionDamping) || !notNegative(wheel.maxSteerDegrees) ||
			wheel.maxSteerDegrees >= 90.0f || !notNegative(wheel.brakeTorque) ||
			!notNegative(wheel.handBrakeTorque) || !notNegative(wheel.grip)) {
		throw std::invalid_argument("VehicleComponent: a value of the wheel is out of range");
	}
}

JPH::Ref<JPH::WheelSettings> toJolt(const VehicleWheel& wheel) {
	auto* settings = new JPH::WheelSettingsWV;
	const float toRest = kShortestSuspension + wheel.suspensionTravel * 0.5f;
	settings->mPosition = bird::toJolt(wheel.position + Vector3(0.0f, toRest, 0.0f));
	settings->mWheelForward = bird::toJolt(kFront);
	settings->mSuspensionMinLength = kShortestSuspension;
	settings->mSuspensionMaxLength = kShortestSuspension + wheel.suspensionTravel;
	settings->mSuspensionSpring.mFrequency = wheel.suspensionHz;
	settings->mSuspensionSpring.mDamping = wheel.suspensionDamping;
	settings->mRadius = wheel.radius;
	settings->mWidth = wheel.width;
	settings->mMaxSteerAngle = JPH::DegreesToRadians(wheel.maxSteerDegrees);
	settings->mMaxBrakeTorque = wheel.brakeTorque;
	settings->mMaxHandBrakeTorque = wheel.handBrakeTorque;
	for (auto& point : settings->mLongitudinalFriction.mPoints) point.mY *= wheel.grip;
	for (auto& point : settings->mLateralFriction.mPoints) point.mY *= wheel.grip;
	return settings;
}

JPH::Ref<JPH::VehicleControllerSettings> drivetrain(
		const VehicleSettings& settings, const std::vector<VehicleWheel>& wheels) {
	auto* controller = new JPH::WheeledVehicleControllerSettings;
	controller->mEngine.mMaxTorque = settings.engineTorque;
	controller->mEngine.mMinRPM = settings.minRpm;
	controller->mEngine.mMaxRPM = settings.maxRpm;
	// Changes gear at the same fractions of the range as Jolt's defaults.
	controller->mTransmission.mShiftUpRPM = settings.maxRpm * (2.0f / 3.0f);
	controller->mTransmission.mShiftDownRPM = settings.maxRpm * (1.0f / 3.0f);
	// Open differentials, which divide the torque evenly. Limited slip sends all of
	// it to the slowest wheel at once; near standstill it then leaps from wheel to
	// wheel, and two machines that differ in the last digit soon disagree.
	controller->mDifferentialLimitedSlipRatio = FLT_MAX;
	for (size_t left = 0; left < wheels.size(); left += 2) {
		const bool paired = left + 1 < wheels.size();
		const bool rightDriven = paired && wheels[left + 1].driven;
		if (!wheels[left].driven && !rightDriven) continue;
		JPH::VehicleDifferentialSettings differential;
		differential.mLeftWheel = wheels[left].driven ? static_cast<int>(left) : -1;
		differential.mRightWheel = rightDriven ? static_cast<int>(left + 1) : -1;
		differential.mLimitedSlipRatio = FLT_MAX;
		controller->mDifferentials.push_back(differential);
	}
	for (JPH::VehicleDifferentialSettings& differential : controller->mDifferentials) {
		differential.mEngineTorqueRatio =
				1.0f / static_cast<float>(controller->mDifferentials.size());
	}
	return controller;
}

}  // namespace

VehicleComponent::VehicleComponent(const VehicleSettings& settings) : m_settings(settings) {
	validate(m_settings);
}

VehicleComponent::~VehicleComponent() {
	_deinit();
}

void VehicleComponent::addWheel(const VehicleWheel& wheel) {
	if (m_world != nullptr) {
		throw std::logic_error("VehicleComponent::addWheel: the vehicle is in a scene already");
	}
	validate(wheel);
	if (m_wheels.size() == kMaxWheels) {
		throw std::length_error("VehicleComponent::addWheel: too many wheels");
	}
	m_wheels.push_back(wheel);
}

size_t VehicleComponent::checkedIndex(int index) const {
	if (index < 0 || index >= getWheelCount()) {
		throw std::out_of_range("VehicleComponent: no wheel " + std::to_string(index));
	}
	return static_cast<size_t>(index);
}

const VehicleWheel& VehicleComponent::getWheel(int index) const {
	return m_wheels[checkedIndex(index)];
}

RigidBodyComponent* VehicleComponent::findBody() const {
	for (const auto& component : m_object->getComponents()) {
		if (auto* body = dynamic_cast<RigidBodyComponent*>(component.get())) return body;
	}
	return nullptr;
}

void VehicleComponent::_init() {
	if (m_wheels.empty()) throw std::logic_error("VehicleComponent: the vehicle has no wheels");
	if (findBody() == nullptr) {
		throw std::logic_error("VehicleComponent: the object needs a RigidBodyComponent");
	}
	m_world = resolvePhysicsWorld(world_object(), "VehicleComponent");
	m_world->_impl().vehicles.push_back(this);
	m_placed = false;
	attach();  // or before the first step, when the body follows later
}

void VehicleComponent::_deinit() {
	if (m_world == nullptr) return;
	_detach();
	auto& vehicles = m_world->_impl().vehicles;
	vehicles.erase(std::remove(vehicles.begin(), vehicles.end(), this), vehicles.end());
	m_world = nullptr;
}

void VehicleComponent::_forgetWorld() {
	_detach();
	m_world = nullptr;
}

void VehicleComponent::attach() {
	RigidBodyComponent* body = findBody();
	if (body == nullptr || body->getWorld() != m_world) return;
	m_body = body;
	m_body->_setVehicle(this);
	// Another machine moves a kinematic body; its wheels are only for show.
	if (body->getMotionType() != MotionType::Dynamic) return;

	JPH::VehicleConstraintSettings settings;
	settings.mForward = bird::toJolt(kFront);
	settings.mMaxPitchRollAngle = JPH::DegreesToRadians(m_settings.maxTiltDegrees);
	for (const VehicleWheel& wheel : m_wheels) settings.mWheels.push_back(toJolt(wheel));
	for (size_t left = 0; left + 1 < m_wheels.size() && m_settings.antiRollStiffness > 0.0f;
			left += 2) {
		JPH::VehicleAntiRollBar bar;
		bar.mLeftWheel = static_cast<int>(left);
		bar.mRightWheel = static_cast<int>(left + 1);
		bar.mStiffness = m_settings.antiRollStiffness;
		settings.mAntiRollBars.push_back(bar);
	}
	settings.mController = drivetrain(m_settings, m_wheels);

	JPH::PhysicsSystem& system = m_world->_impl().system;
	const JPH::BodyID id(body->_bodyId());
	const JPH::ObjectLayer layer = system.GetBodyInterface().GetObjectLayer(id);
	JPH::BodyLockWrite lock(system.GetBodyLockInterface(), id);
	if (!lock.Succeeded()) return;
	auto native = std::make_unique<Native>();
	native->constraint = new JPH::VehicleConstraint(lock.GetBody(), settings);
	native->constraint->SetVehicleCollisionTester(new JPH::VehicleCollisionTesterCastCylinder(layer));
	lock.ReleaseLock();
	system.AddConstraint(native->constraint);
	system.AddStepListener(native->constraint);
	m_native = std::move(native);
}

void VehicleComponent::_detach() {
	if (m_native) {
		JPH::PhysicsSystem& system = m_world->_impl().system;
		system.RemoveStepListener(m_native->constraint);
		system.RemoveConstraint(m_native->constraint);
		m_native.reset();
	}
	if (m_body != nullptr) std::exchange(m_body, nullptr)->_setVehicle(nullptr);
}

void VehicleComponent::setControls(
		float throttle, float steering, float brake, float handBrake) {
	if (!std::isfinite(throttle) || !std::isfinite(steering) || !std::isfinite(brake) ||
			!std::isfinite(handBrake)) {
		throw std::invalid_argument("VehicleComponent::setControls: a value is non-finite");
	}
	m_throttle = std::clamp(throttle, -1.0f, 1.0f);
	m_steering = std::clamp(steering, -1.0f, 1.0f);
	m_brake = std::clamp(brake, 0.0f, 1.0f);
	m_handBrake = std::clamp(handBrake, 0.0f, 1.0f);
}

void VehicleComponent::_preStep() {
	if (m_body == nullptr) attach();
	if (m_body == nullptr) return;
	if (!m_native) {
		showMotion();
		return;
	}
	float throttle = m_throttle;
	float brake = m_brake;
	const float speed = getForwardSpeed();
	if (std::fabs(speed) > kReversingSpeed && speed * throttle < 0.0f) {
		brake = std::max(brake, std::fabs(throttle));
		throttle = 0.0f;
	}
	m_native->controller().SetDriverInput(throttle, m_steering, brake, m_handBrake);
	if (m_throttle != 0.0f || (m_steering != 0.0f && std::fabs(speed) > kReversingSpeed)) {
		m_body->wake();
	}
}

void VehicleComponent::showMotion() {
	const WorldVector3 position = m_object->getWorldPosition();
	if (m_placed) {
		const Vector3 moved(position - m_lastPosition);
		m_shownDistance += glm::dot(moved, m_object->getWorldRotation() * kFront);
	}
	m_lastPosition = position;
	m_placed = true;
}

// ------------------------------------------------------------------- queries

float VehicleComponent::getForwardSpeed() const {
	if (m_body == nullptr) return 0.0f;
	return glm::dot(m_body->getLinearVelocity(), m_object->getWorldRotation() * kFront);
}

float VehicleComponent::getEngineRpm() const {
	return m_native ? m_native->controller().GetEngine().GetCurrentRPM() : 0.0f;
}

int VehicleComponent::getGear() const {
	return m_native ? m_native->controller().GetTransmission().GetCurrentGear() : 0;
}

bool VehicleComponent::isWheelOnGround(int index) const {
	const size_t wheel = checkedIndex(index);
	return m_native && m_native->constraint->GetWheels()[wheel]->HasContact();
}

Vector3 VehicleComponent::getWheelPosition(int index) const {
	const VehicleWheel& wheel = m_wheels[checkedIndex(index)];
	if (!m_native) return wheel.position;
	const JPH::Wheel& state = *m_native->constraint->GetWheels()[static_cast<size_t>(index)];
	const float rest = kShortestSuspension + wheel.suspensionTravel * 0.5f;
	return wheel.position + Vector3(0.0f, rest - state.GetSuspensionLength(), 0.0f);
}

Quaternion VehicleComponent::getWheelRotation(int index) const {
	const VehicleWheel& wheel = m_wheels[checkedIndex(index)];
	float steer = -m_shownSteering * glm::radians(wheel.maxSteerDegrees);
	auto turned = static_cast<float>(
			std::fmod(m_shownDistance / wheel.radius, 2.0 * 3.14159265358979323846));
	if (m_native) {
		const JPH::Wheel& state = *m_native->constraint->GetWheels()[static_cast<size_t>(index)];
		steer = state.GetSteerAngle();
		turned = state.GetRotationAngle();
	}
	// Rolling towards -Z turns the top of the wheel forward: negative about X.
	return glm::angleAxis(steer, Vector3(0.0f, 1.0f, 0.0f)) *
		   glm::angleAxis(-turned, Vector3(1.0f, 0.0f, 0.0f));
}

WorldVector3 VehicleComponent::getWheelWorldPosition(int index) const {
	const Vector3 local = getWheelPosition(index);
	if (m_body == nullptr) {
		return m_object->getWorldPosition() + WorldVector3(m_object->getWorldRotation() * local);
	}
	return m_body->getInterpolatedPosition() +
		   WorldVector3(m_body->getInterpolatedRotation() * local);
}

Quaternion VehicleComponent::getWheelWorldRotation(int index) const {
	const Quaternion body =
			m_body == nullptr ? m_object->getWorldRotation() : m_body->getInterpolatedRotation();
	return body * getWheelRotation(index);
}

// --------------------------------------------------------------------- state

std::optional<DriveState> VehicleComponent::_saveDrive() const {
	if (!m_native) return std::nullopt;
	DriveState drive;
	drive.engineRpm = getEngineRpm();
	// Jolt keeps the remaining times of a change of gear to itself.
	StateMemory memory;
	m_native->controller().GetTransmission().SaveState(memory);
	int gear = 0;
	memory.Read(gear);
	drive.gear = gear;
	memory.Read(drive.clutch);
	memory.Read(drive.switchSeconds);
	memory.Read(drive.releaseSeconds);
	memory.Read(drive.pauseSeconds);
	for (const JPH::Wheel* wheel : m_native->constraint->GetWheels()) {
		drive.wheelSpeeds.push_back(wheel->GetAngularVelocity());
	}
	return drive;
}

void VehicleComponent::_restoreDrive(const DriveState& drive) {
	if (!m_native || drive.wheelSpeeds.size() != m_wheels.size()) return;
	JPH::VehicleTransmission& transmission = m_native->controller().GetTransmission();
	// Jolt looks the gear up in these lists without a check.
	const int lowest = -static_cast<int>(transmission.mReverseGearRatios.size());
	const int highest = static_cast<int>(transmission.mGearRatios.size());
	StateMemory memory;
	memory.Write(std::clamp<int>(drive.gear, lowest, highest));
	memory.Write(std::clamp(drive.clutch, 0.0f, 1.0f));
	memory.Write(std::clamp(drive.switchSeconds, 0.0f, transmission.mSwitchTime));
	memory.Write(std::clamp(drive.releaseSeconds, 0.0f, transmission.mClutchReleaseTime));
	memory.Write(std::clamp(drive.pauseSeconds, 0.0f, transmission.mSwitchLatency));
	transmission.RestoreState(memory);
	m_native->controller().GetEngine().SetCurrentRPM(drive.engineRpm);
	for (size_t wheel = 0; wheel < m_wheels.size(); wheel++) {
		m_native->constraint->GetWheels()[wheel]->SetAngularVelocity(
				std::clamp(drive.wheelSpeeds[wheel], -kMaxWheelSpeed, kMaxWheelSpeed));
	}
}

}  // namespace bird
