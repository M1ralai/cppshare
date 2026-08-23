#ifndef CPPSHARE_PAYLOAD_HPP
#define CPPSHARE_PAYLOAD_HPP

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#define CPPSHARE_PROTOCOL_VERSION 1
#define CPPSHARE_MAX_DATA_SIZE 1024

enum class PacketType : uint8_t {
  JOIN_REQUEST = 1,
  JOIN_ACCEPT = 2,
  JOIN_REFUSE = 3,
  TERMINAL_DATA = 4,
  TERMINAL_RESIZE = 5,
  HEARTBEAT = 6,
  DISCONNECT = 7
};

enum class RefuseReason : uint8_t {
  ROOM_FULL = 1,
  VERSION_MISMATCH = 2
};

#pragma pack(push, 1)

struct PacketHeader {
  PacketType type;
};

struct JoinRequestPacket {
  PacketType type{PacketType::JOIN_REQUEST};
  uint8_t protocolVersion{CPPSHARE_PROTOCOL_VERSION};
  char clientName[16]{0};
};

struct JoinAcceptPacket {
  PacketType type{PacketType::JOIN_ACCEPT};
  uint8_t assignedClientId;
  uint16_t rows;
  uint16_t cols;
};

struct JoinRefusePacket {
  PacketType type{PacketType::JOIN_REFUSE};
  RefuseReason reason;
};

struct TerminalDataPacket {
  PacketType type{PacketType::TERMINAL_DATA};
  uint8_t senderId;
  uint16_t dataLength;
  char data[CPPSHARE_MAX_DATA_SIZE];
};

struct TerminalResizePacket {
  PacketType type{PacketType::TERMINAL_RESIZE};
  uint16_t rows;
  uint16_t cols;
  uint16_t xpixel;
  uint16_t ypixel;
};

struct HeartbeatPacket {
  PacketType type{PacketType::HEARTBEAT};
  uint8_t senderId;
};

struct DisconnectPacket {
  PacketType type{PacketType::DISCONNECT};
  uint8_t clientId;
};

#pragma pack(pop)

struct PeerInfo {
  std::string ip;
  uint16_t port{0};
  uint8_t clientId{0};
  uint64_t lastSeen{0};
};

#endif // !CPPSHARE_PAYLOAD_HPP
