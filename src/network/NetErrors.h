#ifndef BIRD_NETWORK_NETERRORS_H
#define BIRD_NETWORK_NETERRORS_H

#include <stdexcept>
#include <string>

namespace bird {

/** Base class of every failure raised by the network module. */
class NetError : public std::runtime_error {
   public:
	explicit NetError(const std::string& what) : std::runtime_error(what) {}
};

/** A socket could not be opened, bound, or configured. */
class NetSocketError : public NetError {
   public:
	explicit NetSocketError(const std::string& what) : NetError(what) {}
};

/** An address could not be parsed or resolved. */
class NetAddressError : public NetError {
   public:
	explicit NetAddressError(const std::string& what) : NetError(what) {}
};

/** A cryptographic operation or key file failed. */
class NetCryptoError : public NetError {
   public:
	explicit NetCryptoError(const std::string& what) : NetError(what) {}
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETERRORS_H
