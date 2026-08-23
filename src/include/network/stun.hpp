#ifndef CPPSHARE_STUN_HPP
#define CPPSHARE_STUN_HPP

#include "network/connection.hpp"
#include <cstdint>
#include <string>

namespace StunClient {
bool GetPublicEndpoint(Connection &conn, std::string &outPublicIp,
                       uint16_t &outPublicPort,
                       const std::string &stunServer = "stun.l.google.com",
                       uint16_t stunPort = 19302);
} // namespace StunClient

#endif // !CPPSHARE_STUN_HPP
