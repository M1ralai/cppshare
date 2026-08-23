#ifndef CPPSHARE_CONNECTION_HPP
#define CPPSHARE_CONNECTION_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/types.h>

class Connection {
private:
  int socketFd{-1};
  uint16_t localPort{0};

public:
  Connection();
  ~Connection();

  bool Bind(uint16_t port);
  bool SendTo(const std::string &ip, uint16_t port, const void *data,
              size_t size);
  ssize_t ReceiveFrom(void *buffer, size_t maxSize, std::string &outIp,
                      uint16_t &outPort);
  bool SetNonBlocking(bool nonBlocking);
  void Close();

  bool IsOpen() const { return socketFd != -1; }
  uint16_t GetLocalPort() const { return localPort; }
  int GetSocketFd() const { return socketFd; }
};

#endif // !CPPSHARE_CONNECTION_HPP
