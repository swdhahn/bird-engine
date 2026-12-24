/// One server that `Net.findServers` found.
class ServerListing {
  /// Engine-internal.
  const ServerListing({
    required this.name,
    required this.level,
    required this.address,
    required this.port,
    required this.fingerprint,
    required this.delay,
    required this.players,
    required this.maxPlayers,
    required this.passwordRequired,
    required this.nearby,
  });

  /// Chosen by the owner of the server; proves nothing.
  final String name;
  final String level;

  /// Pass [address], [port], and [fingerprint] to `Net.join`: no impostor can
  /// then take the place of this server, not even on the first visit.
  final String address;
  final int port;
  final String fingerprint;

  /// Time for a question and its answer.
  final Duration delay;
  final int players;
  final int maxPlayers;
  final bool passwordRequired;

  /// Found on the local network.
  final bool nearby;
}
