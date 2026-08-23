#ifndef CPPSHARE_ROOM_CODE_HPP
#define CPPSHARE_ROOM_CODE_HPP

#include <cstdint>
#include <string>

struct RoomAddress {
  std::string ip;
  uint16_t port;
};

namespace RoomCode {
std::string Encode(const std::string &ip, uint16_t port);
bool Decode(std::string code, RoomAddress &addr);
} // namespace RoomCode

#endif // !CPPSHARE_ROOM_CODE_HPP
