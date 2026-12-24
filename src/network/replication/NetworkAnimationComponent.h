#ifndef BIRD_NETWORK_REPLICATION_NETWORKANIMATIONCOMPONENT_H
#define BIRD_NETWORK_REPLICATION_NETWORKANIMATIONCOMPONENT_H

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "../../animation/PlaybackClock.h"
#include "../../scene/components/ProcessScript.h"
#include "NetField.h"

namespace bird {

class SkeletalAnimationComponent;
class SkeletalAnimator;

/**
 * Shows the host's animation of an object on every machine.
 *
 * Place this component beside a SkeletalAnimationComponent. The current clip
 * is always shared, with its position, speed, loop mode, and fade, so a late
 * arrival sees the same moment of the same clip. Parameters, triggers, and
 * layer weights are shared once declared, before the object is spawned:
 *
 * @code
 * auto shared = _own_mk<NetworkAnimationComponent>();
 * shared->shareFloat("speed");
 * shared->shareTrigger("jump");
 * object->addComponent(std::move(shared));
 * @endcode
 *
 * Only the host's calls to play(), setFloat(), and so forth count. With
 * setOwnerDrives(true), the machine of the owning player animates that object
 * by itself, at once, exactly as the predicted movement does.
 *
 * Pose graphs are not sent: each machine assigns its own, and the shared
 * parameters steer them.
 */
class NetworkAnimationComponent : public ProcessScriptComponent, public ReplicatedFieldSource {
   public:
	/** What a declared name refers to. */
	enum class Kind : uint8_t { Float = 0, Bool = 1, Int = 2, Trigger = 3, LayerWeight = 4 };

	struct Shared {
		Kind kind = Kind::Float;
		std::string name;
	};

	NetworkAnimationComponent();

	// The fields refer to this instance.
	NetworkAnimationComponent(const NetworkAnimationComponent&) = delete;
	NetworkAnimationComponent& operator=(const NetworkAnimationComponent&) = delete;

	void init() override {}
	void deinit() override {}
	/** On clients, applies what the host shared. */
	void process(float delta) override;

	/**
	 * Shares a float parameter.
	 * @param name Name of the parameter.
	 * @throws std::invalid_argument for an empty name or one declared already.
	 * @throws std::logic_error when the object has been spawned.
	 */
	void shareFloat(const std::string& name);
	/** Shares a bool parameter. @throws as shareFloat() does. */
	void shareBool(const std::string& name);
	/** Shares an int parameter. @throws as shareFloat() does. */
	void shareInt(const std::string& name);
	/** Shares a trigger; none is lost or repeated. @throws as shareFloat() does. */
	void shareTrigger(const std::string& name);
	/** Shares the weight of an animation layer. @throws as shareFloat() does. */
	void shareLayerWeight(const std::string& name);

	/** Whether the owning player's machine ignores the host's animation. */
	void setOwnerDrives(bool ownerDrives) {
		m_ownerDrives = ownerDrives;
	}
	bool getOwnerDrives() const {
		return m_ownerDrives;
	}

	/** Shares one name. @throws as shareFloat() does. */
	BIRD_NO_EXPORT void share(Kind kind, const std::string& name);
	BIRD_NO_EXPORT const std::vector<Shared>& getShared() const {
		return m_shared;
	}
	BIRD_NO_EXPORT const std::vector<ReplicatedField>& _replicatedFields() const override {
		return m_fields;
	}

   private:
	/** A clip and where in time its playback lies. */
	struct Playback {
		/** Position in the sorted clip names, plus one; 0 when no clip plays. */
		uint32_t clip = 0;
		/** Tells a clip that began again from one that merely continues. */
		uint32_t start = 0;
		LoopMode loop = LoopMode::Loop;
		float speed = 1.0f;
		/** PlaybackClock::getPhase() at `anchorSeconds` of server time. */
		float phase = 0.0f;
		double anchorSeconds = 0.0;
		float fadeSeconds = 0.0f;
	};

	WorldObject* owner() const;
	SkeletalAnimationComponent* findAnimation() const;
	const std::vector<std::string>& clipNames(const SkeletalAnimationComponent& animation) const;
	uint32_t readShared(size_t index) const;
	bool receiveShared(size_t index, uint32_t word);
	bool capturePlayback(uint32_t* words) const;
	bool receivePlayback(const uint32_t* words);
	void applyShared(SkeletalAnimator& animator);
	void applyPlayback(SkeletalAnimationComponent& animation, double seconds);

	std::vector<Shared> m_shared;
	std::vector<ReplicatedField> m_fields;
	bool m_ownerDrives = false;

	/** Host: the playback most recently sent, repeated until reality departs from it. */
	mutable Playback m_sent;
	mutable std::vector<std::string> m_clipNames;
	mutable const void* m_clipSource = nullptr;

	/** Client: latest word of each shared name; empty until the first arrival. */
	std::vector<uint32_t> m_received;
	/** Client: triggers that have yet to fire here, by shared name. */
	std::vector<uint8_t> m_unfired;
	/** Client: shared fields of the spawn that have yet to arrive. */
	size_t m_spawnFields = 0;
	/** Client: playback that lies ahead of the moment on display, oldest first. */
	std::deque<Playback> m_upcoming;
	Playback m_shown;
	/** Whether m_shown came from the host, and whether this machine has started its clip. */
	bool m_hasShown = false;
	bool m_started = false;
	/** Seconds since the first state was shown, up to the end of the settling time. */
	float m_shownFor = 0.0f;
	uint32_t m_playedStart = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_NETWORKANIMATIONCOMPONENT_H
