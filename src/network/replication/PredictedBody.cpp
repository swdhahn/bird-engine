#include "PredictedBody.h"

#include <cmath>
#include <cstring>
#include <optional>

#include "../../physics/PhysicsReplay.h"
#include "../../physics/RigidBodyComponent.h"
#include "../../physics/VehicleComponent.h"
#include "../../scene/WorldObject.h"
#include "../wire/BitBuffer.h"
#include "Limits.h"

namespace bird {
namespace {

enum class Kind : uint8_t { None = 0, Character = 1, Body = 2 };
constexpr unsigned kKindBits = 2;
constexpr unsigned kGearBits = 6;
constexpr int kGearBias = 1 << (kGearBits - 1);
constexpr unsigned kWheelBits = 5;
static_assert(VehicleComponent::kMaxWheels < (1u << kWheelBits), "wheel count field");

constexpr double kCharacterDistance = 0.005;
constexpr double kBodyDistance = 0.01;
constexpr float kVelocityTolerance = 0.05f;
constexpr float kRotationTolerance = 1.0e-5f;
/** What a body can gain during a replay beyond its present speed (m/s), and its size (m). */
constexpr float kSpareSpeed = 10.0f;
constexpr float kSpareReach = 1.0f;

void writeDouble(BitWriter& writer, double value) {
	uint64_t raw = 0;
	std::memcpy(&raw, &value, sizeof(raw));
	writer.bits(static_cast<uint32_t>(raw), 32);
	writer.bits(static_cast<uint32_t>(raw >> 32), 32);
}

bool readDouble(BitReader& reader, double& value) {
	uint32_t low = 0;
	uint32_t high = 0;
	if (!reader.bits(low, 32) || !reader.bits(high, 32)) return false;
	const uint64_t raw = (static_cast<uint64_t>(high) << 32) | low;
	std::memcpy(&value, &raw, sizeof(value));
	return std::isfinite(value);
}

bool readWithin(BitReader& reader, float& value, float limit) {
	return reader.f32(value) && limits::within(value, limit);
}

void writeVelocity(BitWriter& writer, const Vector3& value) {
	for (int axis = 0; axis < 3; axis++) {
		writer.f32(glm::clamp(value[axis], -limits::kSpeed, limits::kSpeed));
	}
}

bool readVelocity(BitReader& reader, Vector3& value) {
	return readWithin(reader, value.x, limits::kSpeed) &&
		   readWithin(reader, value.y, limits::kSpeed) &&
		   readWithin(reader, value.z, limits::kSpeed);
}

void writePose(BitWriter& writer, const WorldVector3& position, const Quaternion& rotation) {
	for (int axis = 0; axis < 3; axis++) writeDouble(writer, position[axis]);
	for (int part = 0; part < 4; part++) writer.f32(rotation[part]);
}

bool readPose(BitReader& reader, WorldVector3& position, Quaternion& rotation) {
	for (int axis = 0; axis < 3; axis++) {
		if (!readDouble(reader, position[axis]) ||
				!limits::within(position[axis], limits::kPosition)) {
			return false;
		}
	}
	for (int part = 0; part < 4; part++) {
		if (!reader.f32(rotation[part])) return false;
	}
	return std::fabs(glm::length(rotation) - 1.0f) < 0.01f;
}

void writeDrive(BitWriter& writer, const DriveState& drive) {
	writer.f32(drive.engineRpm);
	writer.bits(static_cast<uint32_t>(drive.gear + kGearBias), kGearBits);
	writer.f32(drive.clutch);
	writer.f32(drive.switchSeconds);
	writer.f32(drive.releaseSeconds);
	writer.f32(drive.pauseSeconds);
	writer.bits(static_cast<uint32_t>(drive.wheelSpeeds.size()), kWheelBits);
	for (const float speed : drive.wheelSpeeds) writer.f32(speed);
}

bool readDrive(BitReader& reader, DriveState& drive) {
	uint32_t gear = 0;
	uint32_t wheels = 0;
	if (!readWithin(reader, drive.engineRpm, limits::kDrive) || !reader.bits(gear, kGearBits) ||
			!readWithin(reader, drive.clutch, limits::kDrive) ||
			!readWithin(reader, drive.switchSeconds, limits::kDrive) ||
			!readWithin(reader, drive.releaseSeconds, limits::kDrive) ||
			!readWithin(reader, drive.pauseSeconds, limits::kDrive) ||
			!reader.bits(wheels, kWheelBits) ||
			wheels > VehicleComponent::kMaxWheels) {
		return false;
	}
	drive.gear = static_cast<int32_t>(gear) - kGearBias;
	drive.wheelSpeeds.resize(wheels);
	for (float& speed : drive.wheelSpeeds) {
		if (!readWithin(reader, speed, limits::kDrive)) return false;
	}
	return true;
}

bool near(const Vector3& left, const Vector3& right) {
	return glm::length(left - right) <= kVelocityTolerance;
}

bool near(const Quaternion& left, const Quaternion& right) {
	return 1.0f - std::fabs(glm::dot(left, right)) <= kRotationTolerance;
}

class PredictedCharacter final : public PredictedBody {
   public:
	explicit PredictedCharacter(CharacterControllerComponent& character)
		: m_character(character) {}

	PredictedState save() const override {
		return m_character.saveState();
	}
	bool agrees(const PredictedState& predicted, const PredictedState& truth) const override {
		const auto* left = std::get_if<CharacterState>(&predicted);
		const auto* right = std::get_if<CharacterState>(&truth);
		return left != nullptr && right != nullptr &&
			   glm::length(left->position - right->position) <= kCharacterDistance &&
			   near(left->velocity, right->velocity) && near(left->knockback, right->knockback) &&
			   near(left->rotation, right->rotation);
	}
	void beginReplay(
			const PredictedState& truth, const PredictedState&, size_t, float) override {
		m_character.restoreState(std::get<CharacterState>(truth));
	}
	void repeatStep(float fixedDelta) override {
		m_character._resimulate(fixedDelta);
	}
	void endReplay() override {}

	VisualOffset shown() const override {
		// A character turns only when the game turns it.
		return {m_character.getInterpolatedPosition(), Quaternion(1.0f, 0.0f, 0.0f, 0.0f)};
	}
	void setVisualOffset(const VisualOffset& offset) override {
		m_character._setVisualOffset(offset.position);
	}
	void release() override {
		m_character.setMoveVelocity(Vector3(0.0f));
	}

   private:
	CharacterControllerComponent& m_character;
};

class PredictedRigidBody final : public PredictedBody {
   public:
	explicit PredictedRigidBody(RigidBodyComponent& body) : m_body(body) {}

	PredictedState save() const override {
		return m_body._saveState();
	}
	bool agrees(const PredictedState& predicted, const PredictedState& truth) const override {
		const auto* left = std::get_if<BodyState>(&predicted);
		const auto* right = std::get_if<BodyState>(&truth);
		return left != nullptr && right != nullptr &&
			   glm::length(left->position - right->position) <= kBodyDistance &&
			   near(left->linearVelocity, right->linearVelocity) &&
			   near(left->angularVelocity, right->angularVelocity) &&
			   near(left->rotation, right->rotation);
	}
	void beginReplay(const PredictedState& truth, const PredictedState& predicted, size_t steps,
			float fixedDelta) override {
		const auto& target = std::get<BodyState>(truth);
		const auto* own = std::get_if<BodyState>(&predicted);
		m_body._restoreState(target, own != nullptr ? own->memory : target.memory);
		const float seconds = fixedDelta * static_cast<float>(steps);
		m_replay.emplace(m_body,
				(glm::length(target.linearVelocity) + kSpareSpeed) * seconds + kSpareReach);
	}
	void repeatStep(float fixedDelta) override {
		m_replay->step(fixedDelta);
	}
	void endReplay() override {
		m_replay.reset();
	}

	VisualOffset shown() const override {
		return {m_body.getInterpolatedPosition(), m_body.getInterpolatedRotation()};
	}
	void setVisualOffset(const VisualOffset& offset) override {
		m_body._setVisualOffset(offset.position, offset.rotation);
	}
	void release() override {
		if (VehicleComponent* vehicle = m_body._vehicle()) {
			vehicle->setControls(0.0f, 0.0f, 1.0f);
		}
	}

   private:
	RigidBodyComponent& m_body;
	/** Also ends when game code throws during a replay. */
	std::optional<PhysicsReplay> m_replay;
};

/** The character, or else the dynamic body, that moves an object. */
struct Mover {
	CharacterControllerComponent* character = nullptr;
	RigidBodyComponent* body = nullptr;
};

Mover findMover(WorldObject& object) {
	Mover mover;
	for (const auto& component : object.getComponents()) {
		if (auto* character = dynamic_cast<CharacterControllerComponent*>(component.get())) {
			return {character, nullptr};
		}
		auto* body = dynamic_cast<RigidBodyComponent*>(component.get());
		if (body != nullptr && body->getMotionType() == MotionType::Dynamic) mover.body = body;
	}
	return mover;
}

}  // namespace

void writeState(BitWriter& writer, const PredictedState& state) {
	if (const auto* character = std::get_if<CharacterState>(&state)) {
		writer.bits(static_cast<uint32_t>(Kind::Character), kKindBits);
		writePose(writer, character->position, character->rotation);
		writeVelocity(writer, character->velocity);
		writeVelocity(writer, character->knockback);
	} else if (const auto* body = std::get_if<BodyState>(&state)) {
		writer.bits(static_cast<uint32_t>(Kind::Body), kKindBits);
		writePose(writer, body->position, body->rotation);
		writeVelocity(writer, body->linearVelocity);
		writeVelocity(writer, body->angularVelocity);
		writer.boolean(body->drive.has_value());
		if (body->drive) writeDrive(writer, *body->drive);
	} else {
		writer.bits(static_cast<uint32_t>(Kind::None), kKindBits);
	}
}

bool readState(BitReader& reader, PredictedState& state) {
	uint32_t kind = 0;
	if (!reader.bits(kind, kKindBits)) return false;
	switch (static_cast<Kind>(kind)) {
		case Kind::None:
			state = std::monostate();
			return true;
		case Kind::Character: {
			CharacterState character;
			const bool valid = readPose(reader, character.position, character.rotation) &&
							   readVelocity(reader, character.velocity) &&
							   readVelocity(reader, character.knockback);
			state = character;
			return valid;
		}
		case Kind::Body: {
			BodyState body;
			bool drives = false;
			if (!readPose(reader, body.position, body.rotation) ||
					!readVelocity(reader, body.linearVelocity) ||
					!readVelocity(reader, body.angularVelocity) || !reader.boolean(drives)) {
				return false;
			}
			if (drives && !readDrive(reader, body.drive.emplace())) return false;
			state = std::move(body);
			return true;
		}
	}
	return false;
}

bool isPredictable(WorldObject& object) {
	const Mover mover = findMover(object);
	return mover.character != nullptr || mover.body != nullptr;
}

std::unique_ptr<PredictedBody> PredictedBody::of(WorldObject& object) {
	const Mover mover = findMover(object);
	if (mover.character != nullptr && mover.character->isInWorld()) {
		return std::make_unique<PredictedCharacter>(*mover.character);
	}
	if (mover.body != nullptr && mover.body->isInWorld()) {
		return std::make_unique<PredictedRigidBody>(*mover.body);
	}
	return nullptr;
}

}  // namespace bird
