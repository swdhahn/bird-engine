#include "MemoryHub.h"

#include <algorithm>
#include <deque>
#include <stdexcept>
#include <vector>

namespace bird {

class MemoryHub::Socket final : public NetSocket {
   public:
	Socket(MemoryHub& hub, const NetEndpoint& local) : m_hub(hub), m_local(local) {
		m_hub.m_sockets.emplace(m_local, this);
	}
	~Socket() override {
		m_hub.m_sockets.erase(m_local);
	}

	bool send(const NetEndpoint& to, const uint8_t* data, size_t size) override {
		requireSendable(data, size);
		const auto target = m_hub.m_sockets.find(to);
		if (target != m_hub.m_sockets.end()) {
			target->second->m_inbox.push_back({m_local, std::vector<uint8_t>(data, data + size)});
		}
		return true;  // an absent peer looks like loss, exactly as with UDP
	}

	bool receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) override {
		if (buffer == nullptr || capacity == 0) {
			throw std::invalid_argument("MemoryHub: empty receive buffer");
		}
		if (m_inbox.empty()) return false;
		const Datagram& front = m_inbox.front();
		from = front.from;
		size = std::min(capacity, front.bytes.size());
		std::copy_n(front.bytes.begin(), size, buffer);
		m_inbox.pop_front();
		return true;
	}

	NetEndpoint localEndpoint() const override {
		return m_local;
	}

   private:
	struct Datagram {
		NetEndpoint from;
		std::vector<uint8_t> bytes;
	};

	MemoryHub& m_hub;
	NetEndpoint m_local;
	std::deque<Datagram> m_inbox;
};

std::unique_ptr<NetSocket> MemoryHub::open() {
	NetEndpoint local;
	local.address[0] = 0xfd;  // unique-local prefix; never collides with a real peer
	for (int byte = 0; byte < 4; byte++) {
		local.address[15 - byte] = static_cast<uint8_t>(m_nextHost >> (8 * byte));
	}
	local.port = 1;
	m_nextHost++;
	return std::make_unique<Socket>(*this, local);
}

std::unique_ptr<NetSocket> MemoryHub::openBeside(const NetSocket& neighbour) {
	NetEndpoint local = neighbour.localEndpoint();
	while (m_sockets.count(local) != 0) local.port++;
	return std::make_unique<Socket>(*this, local);
}

}  // namespace bird
