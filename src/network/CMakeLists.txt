# UDP snapshots, TCP framing, and the socket transport.
add_library(
  network OBJECT
  NetTypes.h
  NetBuffer.h
  NetProtocol.h
  NetProtocol.cpp
  NetTransport.h
  MemoryTransport.h
  MemoryTransport.cpp
  SocketTransport.h
  SocketTransport.cpp
  ServerSettings.h
  ServerSettings.cpp
  NetServer.h
  NetServer.cpp)

target_link_libraries(network PRIVATE glm)
set_target_properties(network PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
if(WIN32)
  target_link_libraries(network PUBLIC ws2_32)
endif()
if(MSVC)
  set_target_properties(network PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
