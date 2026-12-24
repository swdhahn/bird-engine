#include "PhysicsReplay.h"

#include <stdexcept>
#include <vector>

#include "PhysicsInternal.h"
#include "PhysicsWorld.h"
#include "RigidBodyComponent.h"
#include "VehicleComponent.h"

namespace bird {

struct PhysicsReplay::Native {
	/** A body that stands still meanwhile. */
	struct Held {
		JPH::BodyID id;
		JPH::EMotionType motionType;
		bool active;
	};
	/** Another vehicle, which must not run its engine meanwhile. */
	struct Parked {
		VehicleComponent::Native* vehicle;
		bool enabled;
	};

	explicit Native(PhysicsWorldImpl& world) : impl(world) {}

	void hold(const JPH::BodyID& id) {
		JPH::BodyLockWrite lock(impl.system.GetBodyLockInterfaceNoLock(), id);
		if (!lock.Succeeded()) return;
		JPH::Body& body = lock.GetBody();
		held.push_back({id, body.GetMotionType(), body.IsActive()});
		body.SaveState(states);
		if (body.IsDynamic()) body.SetMotionType(JPH::EMotionType::Kinematic);
	}

	PhysicsWorldImpl& impl;
	StateMemory states;
	StateMemory contacts;
	std::vector<Held> held;
	std::vector<Parked> parked;
};

PhysicsReplay::PhysicsReplay(RigidBodyComponent& body, float reach) : m_body(body) {
	if (!body.isInWorld() || body.getMotionType() != MotionType::Dynamic) {
		throw std::logic_error("PhysicsReplay: the body must be dynamic and in a world");
	}
	PhysicsWorldImpl& impl = body.getWorld()->_impl();
	m_native = std::make_unique<Native>(impl);
	Native& native = *m_native;
	JPH::PhysicsSystem& system = impl.system;
	JPH::BodyInterface& bodies = system.GetBodyInterfaceNoLock();
	const JPH::BodyID own(body._bodyId());
	system.SaveState(native.contacts, JPH::EStateRecorderState::Contacts);
	system.SetContactListener(nullptr);

	JPH::BodyIDVector active;
	system.GetActiveBodies(JPH::EBodyType::RigidBody, active);
	for (const JPH::BodyID& id : active) {
		if (id != own) native.hold(id);
	}
	for (const Native::Held& held : native.held) bodies.DeactivateBody(held.id);

	// Sleeping bodies in the way would wake up and move.
	JPH::AABox region = bodies.GetTransformedShape(own).GetWorldSpaceBounds();
	region.ExpandBy(JPH::Vec3::sReplicate(reach));
	JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> near;
	system.GetBroadPhaseQuery().CollideAABox(
			region, near, JPH::SpecifiedBroadPhaseLayerFilter(broad_phase::kMoving));
	for (const JPH::BodyID& id : near.mHits) {
		if (id != own && !bodies.IsActive(id) &&
				bodies.GetMotionType(id) == JPH::EMotionType::Dynamic) {
			native.hold(id);
		}
	}

	for (VehicleComponent* vehicle : impl.vehicles) {
		VehicleComponent::Native* other = vehicle->_native();
		if (other == nullptr || other->constraint->GetVehicleBody()->GetID() == own) continue;
		native.parked.push_back({other, other->constraint->GetEnabled()});
		other->constraint->SetEnabled(false);
		system.RemoveStepListener(other->constraint);
	}
}

PhysicsReplay::~PhysicsReplay() {
	Native& native = *m_native;
	JPH::PhysicsSystem& system = native.impl.system;
	for (const Native::Parked& parked : native.parked) {
		parked.vehicle->constraint->SetEnabled(parked.enabled);
		system.AddStepListener(parked.vehicle->constraint);
	}
	JPH::BodyInterface& bodies = system.GetBodyInterfaceNoLock();
	for (const Native::Held& held : native.held) {
		bodies.SetMotionType(held.id, held.motionType, JPH::EActivation::DontActivate);
		if (held.active) bodies.ActivateBody(held.id);
		JPH::BodyLockWrite lock(system.GetBodyLockInterfaceNoLock(), held.id);
		// After activation, which resets the sleep timer.
		if (lock.Succeeded()) lock.GetBody().RestoreState(native.states);
	}
	// Contacts continue as reported, so that no begin or end is lost or doubled.
	system.RestoreState(native.contacts);
	system.SetContactListener(&native.impl.contacts);
	native.impl.moved.push_back(m_body._bodyId());	// to be drawn at its new place
}

void PhysicsReplay::step(float fixedDelta) {
	PhysicsWorldImpl& impl = m_native->impl;
	if (VehicleComponent* vehicle = m_body._vehicle()) vehicle->_preStep();
	impl.system.Update(
			fixedDelta, 1, impl.server->tempAllocator.get(), impl.server->jobSystem.get());
	JPH::RVec3 position;
	JPH::Quat rotation;
	impl.system.GetBodyInterfaceNoLock().GetPositionAndRotation(
			JPH::BodyID(m_body._bodyId()), position, rotation);
	m_body._writeBack(toBirdWorld(position), toBird(rotation));
}

}  // namespace bird
