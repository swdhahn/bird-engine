# Multiplayer: sockets, encryption, connections, sessions, and object replication.
add_library(
  network OBJECT
  NetErrors.h
  NetStatsReport.h
  NetStatsReport.cpp
  NetworkSystem.h
  NetworkSystem.cpp
  socket/NetEndpoint.h
  socket/NetSocket.h
  socket/UdpSocket.h
  socket/UdpSocket.cpp
  socket/SpscRing.h
  socket/ThreadedUdpSocket.h
  socket/ThreadedUdpSocket.cpp
  socket/MemoryHub.h
  socket/MemoryHub.cpp
  socket/NetSimulator.h
  socket/NetSimulator.cpp
  crypto/ReplayWindow.h
  crypto/CryptoText.h
  crypto/PrivateFile.h
  crypto/PrivateFile.cpp
  crypto/SealedFile.h
  crypto/SealedFile.cpp
  crypto/NetCrypto.h
  crypto/NetCrypto.cpp
  crypto/SecretString.h
  crypto/Sodium.h
  crypto/Handshake.h
  crypto/Handshake.cpp
  connection/NetConnection.h
  connection/NetConnection.cpp
  replication/NetField.h
  replication/EntityState.h
  replication/EntityState.cpp
  replication/SnapshotInterpolator.h
  replication/SnapshotInterpolator.cpp
  replication/NetworkIdentityComponent.h
  replication/NetworkInputComponent.h
  replication/InterestGrid.h
  replication/InterestGrid.cpp
  replication/InputQueue.h
  replication/InputQueue.cpp
  replication/PredictedMotion.h
  replication/PredictedMotion.cpp
  replication/ReplicationSystem.h
  replication/ReplicationSystem.cpp
  level/LevelSystem.h
  level/LevelSystem.cpp
  rpc/CallLimiter.h
  rpc/CallLimiter.cpp
  rpc/RemoteCalls.h
  rpc/RemoteCalls.cpp
  recording/SessionRecording.h
  recording/SessionRecording.cpp
  session/NetClock.h
  session/NetClock.cpp
  session/KnownServers.h
  session/KnownServers.cpp
  session/ServerSettings.h
  session/ServerSettings.cpp
  session/NetSession.h
  session/NetSession.cpp
  wire/NetBuffer.h
  wire/BitBuffer.h
  wire/NetValue.h
  wire/NetValue.cpp
  wire/Quantize.h)

target_link_libraries(network PRIVATE glm bird_sodium)
set_target_properties(network PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
if(WIN32)
  target_link_libraries(network PUBLIC ws2_32)
endif()
if(MSVC)
  set_target_properties(network PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
