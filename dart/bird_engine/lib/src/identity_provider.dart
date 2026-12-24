import 'dart:typed_data';

/// What a proof of identity must be bound to. Equal on both ends of one
/// connection.
class IdentityRequest {
  /// Engine-internal.
  const IdentityRequest(this.challenge, this.serverKey);

  /// 32 secret bytes that belong to this connection alone. A proof that covers
  /// them is worthless on any other connection.
  final Uint8List challenge;

  /// Public key of the server that asks.
  final Uint8List serverKey;
}

/// Establishes who a player is, for example through an account elsewhere.
///
/// Register one with `Net.registerIdentityProvider`, on clients and servers
/// alike. Either function may await an external service, for at most ten
/// seconds; an exception refuses the player.
///
/// When the proof is a token of an external service, have that service bind
/// the token to [IdentityRequest.challenge], or at least to the server.
/// Otherwise a malicious server could use the token elsewhere in the player's
/// name.
abstract interface class IdentityProvider {
  /// Name by which servers accept this provider: 1 to 32 printable characters.
  String get name;

  /// On the player's machine: proves who the player is, in at most 12 KB.
  Future<Uint8List> prove(IdentityRequest request);

  /// On the host: verifies a proof, which may contain anything whatsoever.
  /// Returns an id of at most 128 bytes, always the same for one player and
  /// never for two.
  Future<String> verify(IdentityRequest request, Uint8List proof);
}
