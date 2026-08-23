#ifndef CPPSHARE_TERMINAL_HPP
#define CPPSHARE_TERMINAL_HPP

#include "network/connection.hpp"
#include "network/payload.hpp"

#include <csignal>
#include <queue>
#include <string>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

enum class EventType {
  None = 0,
  ReadLocal,
  WriteLocal,
  NetworkRead,
  WindowResize,
  Hangup,
  Error
};

enum class TerminalMode { Local, Host, Client };

class TerminalEvent {
private:
  int stdin_fd;
  int master_fd;
  int network_fd;
  pid_t child_pid;
  std::queue<EventType> pending_events;

#if defined(__APPLE__)
  int queue_fd;
#elif defined(__linux__)
  int epoll_fd;
  int signal_fd;
#endif

public:
  TerminalEvent();
  ~TerminalEvent();

  TerminalEvent(const TerminalEvent &) = delete;
  TerminalEvent &operator=(const TerminalEvent &) = delete;
  TerminalEvent(TerminalEvent &&other) noexcept;
  TerminalEvent &operator=(TerminalEvent &&other) noexcept;

  void Register(int master_fd, int stdin_fd = STDIN_FILENO,
                pid_t child_pid = -1, int network_fd = -1);
  EventType Listen();
};

class Terminal {
private:
  int fd;
  pid_t child_pid;
  bool running;
  termios setting;
  TerminalEvent event_bus;
  TerminalMode mode;

  Connection connection;
  std::vector<PeerInfo> clients;
  uint8_t next_client_id;
  bool accepting_clients;

  std::string host_ip;
  uint16_t host_port;
  uint8_t my_client_id;

  void Read();
  void Write();
  void HandleResize();
  void HandleNetwork();

  void Broadcast(const void *data, size_t size, uint8_t exclude_id = 0);
  void HandleJoinRequest(const std::string &ip, uint16_t port,
                         const JoinRequestPacket &pkt);
  void HandleClientData(const std::string &ip, uint16_t port,
                        const TerminalDataPacket &pkt);
  void HandleClientDisconnect(uint8_t client_id);

  void HandleHostData(const TerminalDataPacket &pkt);
  void HandleHostResize(const TerminalResizePacket &pkt);

public:
  Terminal();
  Terminal(uint16_t listen_port,
           const std::vector<PeerInfo> &initial_clients = {},
           bool accept_new_clients = false);
  Terminal(const std::string &host_ip, uint16_t host_port, uint16_t local_port);

  ~Terminal();

  Terminal(const Terminal &) = delete;
  Terminal &operator=(const Terminal &) = delete;

  void EventPoll();
  void Stop();
  void SetAcceptingClients(bool accepting);
  const std::vector<PeerInfo> &GetClients() const;
  size_t GetClientCount() const;
};

#endif // !CPPSHARE_TERMINAL_HPP
