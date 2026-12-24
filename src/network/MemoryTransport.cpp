#include "MemoryTransport.h"

#include <stdexcept>
#include <utility>

namespace bird {

MemoryTransport::MemoryTransport(std::string name) : m_name(std::move(name)) {
	m_local.host = m_name;
	m_local.port = 1;
}

MemoryTransport::~MemoryTransport() {
	close();
}

void MemoryTransport::pairWith(MemoryTransport& other) {
	if (m_peer != nullptr || other.m_peer != nullptr) {
		throw std::logic_error("MemoryTransport: already paired");
	}
	if (this == &other) {
		throw std::invalid_argument("MemoryTransport: cannot pair with itself");
	}
	m_peer = &other;
	other.m_peer = this;
	m_remote.host = other.m_name;
	m_remote.port = 1;
	other.m_remote.host = m_name;
	other.m_remote.port = 1;
	m_local.port = 1;
	other.m_local.port = 1;
}

void MemoryTransport::setIncomingUdpDropEvery(int interval) {
	if (interval < 0) {
		throw std::invalid_argument("MemoryTransport: drop interval is negative");
	}
	m_dropEvery = interval;
}

void MemoryTransport::setIncomingUdpReorder(bool enabled) { m_reorder = enabled; }

void MemoryTransport::setIncomingTcpChunk(size_t bytes) { m_tcpChunk = bytes; }

void MemoryTransport::flushRemainder() {
	ensureOpen();
	for (std::vector<uint8_t>& packet : m_udpPending) {
		InboundUdp inbound;
		inbound.from = m_remote;
		inbound.bytes = std::move(packet);
		m_udpReady.push_back(std::move(inbound));
	}
	m_udpPending.clear();
}

void MemoryTransport::ensureOpen() const {
	if (!m_open) throw std::logic_error("MemoryTransport: closed");
}

void MemoryTransport::enqueueUdp(std::vector<uint8_t> bytes) {
	m_udpSeen++;
	if (m_dropEvery > 0 && (m_udpSeen % m_dropEvery) == 0) return;
	m_udpPending.push_back(std::move(bytes));
}

void MemoryTransport::enqueueTcp(const uint8_t* data, size_t size) {
	if (size == 0) return;
	m_tcpPending.insert(m_tcpPending.end(), data, data + size);
}

void MemoryTransport::sendUdp(const NetAddress& to, const uint8_t* data, size_t size) {
	ensureOpen();
	if (m_peer == nullptr) throw std::logic_error("MemoryTransport: not paired");
	if (to != m_remote) {
		throw std::invalid_argument("MemoryTransport: unknown UDP destination");
	}
	if (size > 65507u) throw std::invalid_argument("MemoryTransport: UDP datagram too large");
	if (size > 0 && data == nullptr) {
		throw std::invalid_argument("MemoryTransport: null UDP payload");
	}
	m_peer->enqueueUdp(std::vector<uint8_t>(data, data + size));
}

void MemoryTransport::sendTcp(uint32_t peerId, const uint8_t* data, size_t size) {
	ensureOpen();
	if (m_peer == nullptr) throw std::logic_error("MemoryTransport: not paired");
	if (peerId != 1) throw std::invalid_argument("MemoryTransport: unknown TCP peer");
	if (size > 0 && data == nullptr) {
		throw std::invalid_argument("MemoryTransport: null TCP payload");
	}
	m_peer->enqueueTcp(data, size);
}

void MemoryTransport::poll() {
	if (!m_open) return;
	if (m_peer != nullptr && !m_announced) {
		PeerEvent event;
		event.kind = PeerEvent::Kind::Connected;
		event.peerId = 1;
		event.address = m_remote;
		m_events.push_back(event);
		m_announced = true;
	}
	if (m_reorder) {
		while (m_udpPending.size() >= 2) {
			InboundUdp second;
			second.from = m_remote;
			second.bytes = std::move(m_udpPending[1]);
			InboundUdp first;
			first.from = m_remote;
			first.bytes = std::move(m_udpPending[0]);
			m_udpPending.erase(m_udpPending.begin(), m_udpPending.begin() + 2);
			m_udpReady.push_back(std::move(second));
			m_udpReady.push_back(std::move(first));
		}
	} else {
		for (std::vector<uint8_t>& packet : m_udpPending) {
			InboundUdp inbound;
			inbound.from = m_remote;
			inbound.bytes = std::move(packet);
			m_udpReady.push_back(std::move(inbound));
		}
		m_udpPending.clear();
	}
	if (!m_tcpPending.empty()) {
		const size_t count =
			(m_tcpChunk == 0 || m_tcpChunk > m_tcpPending.size()) ? m_tcpPending.size()
																  : m_tcpChunk;
		InboundTcp chunk;
		chunk.peerId = 1;
		chunk.bytes.assign(m_tcpPending.begin(), m_tcpPending.begin() +
													 static_cast<std::ptrdiff_t>(count));
		m_tcpPending.erase(m_tcpPending.begin(),
						   m_tcpPending.begin() + static_cast<std::ptrdiff_t>(count));
		m_tcpReady.push_back(std::move(chunk));
	}
}

std::vector<InboundUdp> MemoryTransport::takeUdp() {
	std::vector<InboundUdp> taken;
	taken.swap(m_udpReady);
	return taken;
}

std::vector<InboundTcp> MemoryTransport::takeTcp() {
	std::vector<InboundTcp> taken;
	taken.swap(m_tcpReady);
	return taken;
}

std::vector<PeerEvent> MemoryTransport::takePeerEvents() {
	std::vector<PeerEvent> taken;
	taken.swap(m_events);
	return taken;
}

void MemoryTransport::disconnectPeer(uint32_t peerId) {
	if (!m_open) return;
	if (peerId != 1) throw std::invalid_argument("MemoryTransport: unknown TCP peer");
	close();
}

void MemoryTransport::close() {
	if (!m_open) return;
	m_open = false;
	if (m_peer != nullptr) {
		MemoryTransport* peer = m_peer;
		m_peer = nullptr;
		if (peer->m_peer == this) peer->m_peer = nullptr;
		if (peer->m_open) {
			PeerEvent event;
			event.kind = PeerEvent::Kind::Disconnected;
			event.peerId = 1;
			event.address = peer->m_remote;
			peer->m_events.push_back(event);
		}
		PeerEvent local;
		local.kind = PeerEvent::Kind::Disconnected;
		local.peerId = 1;
		local.address = m_remote;
		m_events.push_back(local);
	}
}

}  // namespace bird
