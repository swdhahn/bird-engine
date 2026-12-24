#ifndef BIRD_NETWORK_REPLICATION_NETWORKIDENTITYCOMPONENT_H
#define BIRD_NETWORK_REPLICATION_NETWORKIDENTITYCOMPONENT_H

#include <cstdint>
#include <optional>

#include "../../scene/components/Component.h"

namespace bird {

class ReplicationSystem;

/**
 * Marks an object that exists on every machine of a session. Attached by
 * ReplicationSystem::spawn() and, on clients, when the spawn arrives.
 */
class NetworkIdentityComponent : public Component {
   public:
	NetworkIdentityComponent(ReplicationSystem& system, uint32_t netId, uint32_t ownerPeerId,
			bool authority, bool locallyOwned)
		: m_system(&system),
		  m_netId(netId),
		  m_ownerPeerId(ownerPeerId),
		  m_authority(authority),
		  m_locallyOwned(locallyOwned) {}

	/** Also covers objects destroyed before they entered a scene. */
	~NetworkIdentityComponent() override {
		NetworkIdentityComponent::deinit();
	}

	void init() override {}
	/** Ends replication: removing the object on the host removes it everywhere. */
	void deinit() override;

	/** The identity of an object, or null when the object is not replicated. */
	static const NetworkIdentityComponent* find(WorldObject& object);

	/** Same on every machine; never reused within a session. */
	uint32_t getNetId() const {
		return m_netId;
	}
	/** The player this object belongs to; kHostPeerId for the world's own objects. */
	uint32_t getOwnerPeerId() const {
		return m_ownerPeerId;
	}
	/**
	 * True where the object is simulated: on the host. Scripts that move the
	 * object or change replicated fields must do so only there.
	 */
	bool hasAuthority() const {
		return m_authority;
	}

	/** True on the machine of the player this object belongs to. */
	bool isLocallyOwned() const {
		return m_locallyOwned;
	}

	/**
	 * Engine-internal: the moment of server time this machine shows for the
	 * object. Empty until the host's clock is known.
	 */
	std::optional<double> _shownSeconds() const;

	/** Engine-internal: the system is being destroyed first. */
	void _detach() {
		m_system = nullptr;
	}

   private:
	ReplicationSystem* m_system;
	uint32_t m_netId;
	uint32_t m_ownerPeerId;
	bool m_authority;
	bool m_locallyOwned;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_NETWORKIDENTITYCOMPONENT_H
