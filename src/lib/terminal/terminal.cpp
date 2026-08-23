#include "terminal/terminal.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/event.h>
#include <sys/time.h>
#include <util.h>
#elif defined(__linux__)
#include <pty.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#endif

static bool g_raw_mode_enabled = false;
static termios g_original_termios;

static void EmergencyTerminalRestore() {
  if (g_raw_mode_enabled) {
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_original_termios);
    g_raw_mode_enabled = false;
  }
}

static void EmergencySignalHandler(int sig) {
  EmergencyTerminalRestore();
  signal(sig, SIG_DFL);
  raise(sig);
}

TerminalEvent::TerminalEvent()
    : stdin_fd(-1), master_fd(-1), network_fd(-1), child_pid(-1) {
#if defined(__APPLE__)
  this->queue_fd = -1;
#elif defined(__linux__)
  this->epoll_fd = -1;
  this->signal_fd = -1;
#endif
}

TerminalEvent::~TerminalEvent() {
#if defined(__APPLE__)
  if (this->queue_fd >= 0) {
    close(this->queue_fd);
    this->queue_fd = -1;
  }
#elif defined(__linux__)
  if (this->signal_fd >= 0) {
    close(this->signal_fd);
    this->signal_fd = -1;
  }
  if (this->epoll_fd >= 0) {
    close(this->epoll_fd);
    this->epoll_fd = -1;
  }
#endif
}

TerminalEvent::TerminalEvent(TerminalEvent &&other) noexcept
    : stdin_fd(other.stdin_fd), master_fd(other.master_fd),
      network_fd(other.network_fd), child_pid(other.child_pid),
      pending_events(std::move(other.pending_events)) {
#if defined(__APPLE__)
  this->queue_fd = other.queue_fd;
  other.queue_fd = -1;
#elif defined(__linux__)
  this->epoll_fd = other.epoll_fd;
  this->signal_fd = other.signal_fd;
  other.epoll_fd = -1;
  other.signal_fd = -1;
#endif
  other.stdin_fd = -1;
  other.master_fd = -1;
  other.network_fd = -1;
  other.child_pid = -1;
}

TerminalEvent &TerminalEvent::operator=(TerminalEvent &&other) noexcept {
  if (this != &other) {
#if defined(__APPLE__)
    if (this->queue_fd >= 0) {
      close(this->queue_fd);
    }
    this->queue_fd = other.queue_fd;
    other.queue_fd = -1;
#elif defined(__linux__)
    if (this->signal_fd >= 0) {
      close(this->signal_fd);
    }
    if (this->epoll_fd >= 0) {
      close(this->epoll_fd);
    }
    this->epoll_fd = other.epoll_fd;
    this->signal_fd = other.signal_fd;
    other.epoll_fd = -1;
    other.signal_fd = -1;
#endif
    this->stdin_fd = other.stdin_fd;
    this->master_fd = other.master_fd;
    this->network_fd = other.network_fd;
    this->child_pid = other.child_pid;
    this->pending_events = std::move(other.pending_events);
    other.stdin_fd = -1;
    other.master_fd = -1;
    other.network_fd = -1;
    other.child_pid = -1;
  }
  return *this;
}

void TerminalEvent::Register(int master_fd, int stdin_fd, pid_t child_pid,
                             int network_fd) {
  this->master_fd = master_fd;
  this->stdin_fd = stdin_fd;
  this->child_pid = child_pid;
  this->network_fd = network_fd;

#if defined(__APPLE__)
  if (this->queue_fd >= 0) {
    close(this->queue_fd);
  }
  this->queue_fd = kqueue();
  if (this->queue_fd < 0)
    return;

  sigset_t mask;
  sigemptyset(&mask);
  sigaddset(&mask, SIGWINCH);
  sigprocmask(SIG_BLOCK, &mask, nullptr);

  struct kevent change_events[5];
  int n_events = 0;

  if (this->stdin_fd >= 0) {
    EV_SET(&change_events[n_events++], this->stdin_fd, EVFILT_READ,
           EV_ADD | EV_ENABLE, 0, 0,
           reinterpret_cast<void *>(
               static_cast<uintptr_t>(EventType::WriteLocal)));
  }

  if (this->master_fd >= 0) {
    EV_SET(
        &change_events[n_events++], this->master_fd, EVFILT_READ,
        EV_ADD | EV_ENABLE, 0, 0,
        reinterpret_cast<void *>(static_cast<uintptr_t>(EventType::ReadLocal)));
  }

  if (this->network_fd >= 0) {
    EV_SET(&change_events[n_events++], this->network_fd, EVFILT_READ,
           EV_ADD | EV_ENABLE, 0, 0,
           reinterpret_cast<void *>(
               static_cast<uintptr_t>(EventType::NetworkRead)));
  }

  EV_SET(&change_events[n_events++], SIGWINCH, EVFILT_SIGNAL,
         EV_ADD | EV_ENABLE, 0, 0,
         reinterpret_cast<void *>(
             static_cast<uintptr_t>(EventType::WindowResize)));

  if (this->child_pid > 0) {
    EV_SET(&change_events[n_events++], this->child_pid, EVFILT_PROC,
           EV_ADD | EV_ENABLE, NOTE_EXIT, 0,
           reinterpret_cast<void *>(static_cast<uintptr_t>(EventType::Hangup)));
  }

  kevent(this->queue_fd, change_events, n_events, nullptr, 0, nullptr);

#elif defined(__linux__)
  if (this->epoll_fd >= 0)
    close(this->epoll_fd);
  if (this->signal_fd >= 0)
    close(this->signal_fd);
  this->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
  if (this->epoll_fd < 0)
    return;

  if (this->stdin_fd >= 0) {
    struct epoll_event ev_stdin{};
    ev_stdin.events = EPOLLIN;
    ev_stdin.data.u32 = static_cast<uint32_t>(EventType::WriteLocal);
    epoll_ctl(this->epoll_fd, EPOLL_CTL_ADD, this->stdin_fd, &ev_stdin);
  }

  if (this->master_fd >= 0) {
    struct epoll_event ev_master{};
    ev_master.events = EPOLLIN | EPOLLHUP | EPOLLRDHUP | EPOLLERR;
    ev_master.data.u32 = static_cast<uint32_t>(EventType::ReadLocal);
    epoll_ctl(this->epoll_fd, EPOLL_CTL_ADD, this->master_fd, &ev_master);
  }

  if (this->network_fd >= 0) {
    struct epoll_event ev_net{};
    ev_net.events = EPOLLIN;
    ev_net.data.u32 = static_cast<uint32_t>(EventType::NetworkRead);
    epoll_ctl(this->epoll_fd, EPOLL_CTL_ADD, this->network_fd, &ev_net);
  }

  sigset_t sig_mask;
  sigemptyset(&sig_mask);
  sigaddset(&sig_mask, SIGWINCH);
  sigaddset(&sig_mask, SIGCHLD);
  sigprocmask(SIG_BLOCK, &sig_mask, nullptr);

  this->signal_fd = signalfd(-1, &sig_mask, SFD_NONBLOCK | SFD_CLOEXEC);
  if (this->signal_fd >= 0) {
    struct epoll_event ev_sig{};
    ev_sig.events = EPOLLIN;
    ev_sig.data.u32 = static_cast<uint32_t>(EventType::WindowResize);
    epoll_ctl(this->epoll_fd, EPOLL_CTL_ADD, this->signal_fd, &ev_sig);
  }
#endif
}

EventType TerminalEvent::Listen() {
  if (!this->pending_events.empty()) {
    EventType ev = this->pending_events.front();
    this->pending_events.pop();
    return ev;
  }
#if defined(__APPLE__)
  if (this->queue_fd < 0)
    return EventType::Error;
  struct kevent events[8];
  int n = 0;
  while (true) {
    n = kevent(this->queue_fd, nullptr, 0, events, 8, nullptr);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return EventType::Error;
    }
    break;
  }
  for (int i = 0; i < n; ++i) {
    if (events[i].filter == EVFILT_SIGNAL)
      this->pending_events.push(EventType::WindowResize);
    else if (events[i].filter == EVFILT_PROC)
      this->pending_events.push(EventType::Hangup);
    else if (events[i].filter == EVFILT_READ) {
      if (events[i].flags & (EV_EOF | EV_ERROR)) {
        if (static_cast<int>(events[i].ident) == this->master_fd) {
          this->pending_events.push(EventType::Hangup);
          continue;
        }
      }
      uintptr_t udata = reinterpret_cast<uintptr_t>(events[i].udata);
      this->pending_events.push(static_cast<EventType>(udata));
    }
  }
#elif defined(__linux__)
  if (this->epoll_fd < 0)
    return EventType::Error;
  struct epoll_event events[8];
  int n = 0;
  while (true) {
    n = epoll_wait(this->epoll_fd, events, 8, -1);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      return EventType::Error;
    }
    break;
  }
  for (int i = 0; i < n; ++i) {
    if (this->signal_fd >= 0 &&
        events[i].data.u32 == static_cast<uint32_t>(EventType::WindowResize)) {
      struct signalfd_siginfo fdsi;
      while (read(this->signal_fd, &fdsi, sizeof(fdsi)) == sizeof(fdsi)) {
        if (fdsi.ssi_signo == SIGWINCH)
          this->pending_events.push(EventType::WindowResize);
        else if (fdsi.ssi_signo == SIGCHLD)
          this->pending_events.push(EventType::Hangup);
      }
      continue;
    }
    if (events[i].events & (EPOLLHUP | EPOLLRDHUP | EPOLLERR)) {
      if (events[i].data.u32 == static_cast<uint32_t>(EventType::ReadLocal)) {
        this->pending_events.push(EventType::Hangup);
        continue;
      }
    }
    this->pending_events.push(static_cast<EventType>(events[i].data.u32));
  }
#endif
  if (this->pending_events.empty())
    return EventType::None;
  EventType ev = this->pending_events.front();
  this->pending_events.pop();
  return ev;
}

static void SetupRawMode(termios &setting) {
  tcgetattr(STDIN_FILENO, &setting);
  g_original_termios = setting;
  g_raw_mode_enabled = true;
  std::atexit(EmergencyTerminalRestore);
  signal(SIGINT, EmergencySignalHandler);
  signal(SIGTERM, EmergencySignalHandler);
  signal(SIGHUP, EmergencySignalHandler);
  termios raw = setting;
  cfmakeraw(&raw);
  tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
}

static pid_t SpawnShell(int &master_fd) {
  pid_t pid = forkpty(&master_fd, nullptr, nullptr, nullptr);
  if (pid == 0) {
    setenv("CPPSHARE_SESSION", "1", 1);
    const char *shell = getenv("SHELL");
    if (!shell)
      shell = "/bin/zsh";
    execl(shell, shell, nullptr);
    _exit(-1);
  }
  return pid;
}

Terminal::Terminal()
    : fd(-1), child_pid(-1), running(false), mode(TerminalMode::Local),
      next_client_id(1), accepting_clients(false), host_port(0),
      my_client_id(0) {
  this->child_pid = SpawnShell(this->fd);
  if (this->child_pid > 0) {
    SetupRawMode(this->setting);
    this->HandleResize();
    this->event_bus.Register(this->fd, STDIN_FILENO, this->child_pid);
  }
}

Terminal::Terminal(uint16_t listen_port,
                   const std::vector<PeerInfo> &initial_clients,
                   bool accept_new_clients)
    : fd(-1), child_pid(-1), running(false), mode(TerminalMode::Host),
      clients(initial_clients), next_client_id(1),
      accepting_clients(accept_new_clients), host_port(0), my_client_id(0) {
  for (const auto &c : this->clients) {
    if (c.clientId >= this->next_client_id) {
      this->next_client_id = c.clientId + 1;
    }
  }

  if (!this->connection.Bind(listen_port)) {
    fprintf(stderr, "[Host] Port %u'a bağlanılamadı.\n", listen_port);
    return;
  }
  this->connection.SetNonBlocking(true);
  this->child_pid = SpawnShell(this->fd);
  if (this->child_pid > 0) {
    SetupRawMode(this->setting);
    this->HandleResize();
    this->event_bus.Register(this->fd, STDIN_FILENO, this->child_pid,
                             this->connection.GetSocketFd());
  }
}

#include "network/stun.hpp"

Terminal::Terminal(const std::string &host_ip, uint16_t host_port,
                   uint16_t local_port)
    : fd(-1), child_pid(-1), running(false), mode(TerminalMode::Client),
      next_client_id(0), accepting_clients(false), host_ip(host_ip),
      host_port(host_port), my_client_id(0) {
  uint16_t port = local_port;
  while (!this->connection.Bind(port) && port < local_port + 20) {
    port++;
  }
  if (!this->connection.IsOpen()) {
    fprintf(stderr, "[Client] Port %u'a bağlanılamadı.\n", local_port);
    return;
  }
  this->connection.SetNonBlocking(true);

  // İstemci tarafı STUN ile kendi NAT portunu ısıtır / delik açar
  std::string myPubIp;
  uint16_t myPubPort = 0;
  StunClient::GetPublicEndpoint(this->connection, myPubIp, myPubPort);

  SetupRawMode(this->setting);
  JoinRequestPacket join{};
  join.type = PacketType::JOIN_REQUEST;
  join.protocolVersion = CPPSHARE_PROTOCOL_VERSION;

  uint8_t buf[2048];
  std::string sender_ip;
  uint16_t sender_port = 0;
  bool accepted = false;

  // 10 saniye boyunca (100 deneme x 100ms) delme ve katılma paketleri gönder
  for (int attempt = 0; attempt < 100; ++attempt) {
    this->connection.SendTo(this->host_ip, this->host_port, &join,
                            sizeof(join));
    if (this->host_ip != "127.0.0.1") {
      this->connection.SendTo("127.0.0.1", this->host_port, &join,
                              sizeof(join));
    }

    for (int check = 0; check < 5; ++check) {
      ssize_t n = this->connection.ReceiveFrom(buf, sizeof(buf), sender_ip,
                                              sender_port);
      if (n >= static_cast<ssize_t>(sizeof(PacketHeader))) {
        auto *hdr = reinterpret_cast<PacketHeader *>(buf);
        if (hdr->type == PacketType::JOIN_ACCEPT &&
            n >= static_cast<ssize_t>(sizeof(JoinAcceptPacket))) {
          auto *accept = reinterpret_cast<JoinAcceptPacket *>(buf);
          this->my_client_id = accept->assignedClientId;
          struct winsize ws{};
          ws.ws_row = accept->rows;
          ws.ws_col = accept->cols;
          fprintf(stderr, "\033[8;%d;%dt", ws.ws_row, ws.ws_col);
          if (!sender_ip.empty()) {
            this->host_ip = sender_ip;
            this->host_port = (sender_port == 0) ? this->host_port : sender_port;
          }
          accepted = true;
          break;
        } else if (hdr->type == PacketType::JOIN_REFUSE) {
          fprintf(stderr, "[Client] Bağlantı reddedildi.\n");
          EmergencyTerminalRestore();
          return;
        }
      }
      usleep(20000);
    }

    if (accepted)
      break;
  }

  if (!accepted) {
    fprintf(stderr, "[Client] Zaman aşımı, Host'a ulaşılamadı.\n");
    EmergencyTerminalRestore();
    return;
  }
  this->event_bus.Register(-1, STDIN_FILENO, -1,
                           this->connection.GetSocketFd());
}

void Terminal::HandleResize() {
  if (this->fd < 0)
    return;
  struct winsize ws{};
  if (ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == 0) {
    ioctl(this->fd, TIOCSWINSZ, &ws);
    if (this->mode == TerminalMode::Host) {
      TerminalResizePacket pkt{};
      pkt.type = PacketType::TERMINAL_RESIZE;
      pkt.rows = ws.ws_row;
      pkt.cols = ws.ws_col;
      pkt.xpixel = ws.ws_xpixel;
      pkt.ypixel = ws.ws_ypixel;
      this->Broadcast(&pkt, sizeof(pkt));
    }
  }
}

void Terminal::Write() {
  const size_t buffer_len = 1024;
  char buffer[buffer_len];
  ssize_t n = read(STDIN_FILENO, buffer, buffer_len);
  if (n <= 0) {
    this->running = false;
    return;
  }
  for (ssize_t i = 0; i < n; ++i) {
    if (buffer[i] == 0x03) {
      this->Stop();
      return;
    }
  }
  if (this->mode == TerminalMode::Client) {
    TerminalDataPacket pkt{};
    pkt.type = PacketType::TERMINAL_DATA;
    pkt.senderId = this->my_client_id;
    pkt.dataLength = static_cast<uint16_t>(n);
    std::memcpy(pkt.data, buffer, static_cast<size_t>(n));
    size_t pkt_size =
        offsetof(TerminalDataPacket, data) + static_cast<size_t>(n);
    this->connection.SendTo(this->host_ip, this->host_port, &pkt, pkt_size);
  } else {
    write(this->fd, buffer, static_cast<size_t>(n));
  }
}

void Terminal::Read() {
  const size_t buffer_len = 1024;
  char buffer[buffer_len];
  ssize_t n = read(this->fd, buffer, buffer_len);
  if (n <= 0) {
    this->running = false;
    return;
  }
  write(STDOUT_FILENO, buffer, static_cast<size_t>(n));
  if (this->mode == TerminalMode::Host && !this->clients.empty()) {
    TerminalDataPacket pkt{};
    pkt.type = PacketType::TERMINAL_DATA;
    pkt.senderId = 0;
    pkt.dataLength = static_cast<uint16_t>(n);
    std::memcpy(pkt.data, buffer, static_cast<size_t>(n));
    size_t pkt_size =
        offsetof(TerminalDataPacket, data) + static_cast<size_t>(n);
    this->Broadcast(&pkt, pkt_size);
  }
}

void Terminal::HandleNetwork() {
  uint8_t buf[2048];
  std::string sender_ip;
  uint16_t sender_port = 0;
  while (true) {
    ssize_t n =
        this->connection.ReceiveFrom(buf, sizeof(buf), sender_ip, sender_port);
    if (n <= 0)
      break;
    if (n < static_cast<ssize_t>(sizeof(PacketHeader)))
      continue;
    auto *hdr = reinterpret_cast<PacketHeader *>(buf);
    if (this->mode == TerminalMode::Host) {
      switch (hdr->type) {
      case PacketType::JOIN_REQUEST:
        if (n >= static_cast<ssize_t>(sizeof(JoinRequestPacket)))
          this->HandleJoinRequest(sender_ip, sender_port,
                                  *reinterpret_cast<JoinRequestPacket *>(buf));
        break;
      case PacketType::TERMINAL_DATA:
        if (n >= static_cast<ssize_t>(offsetof(TerminalDataPacket, data) + 1))
          this->HandleClientData(sender_ip, sender_port,
                                 *reinterpret_cast<TerminalDataPacket *>(buf));
        break;
      case PacketType::DISCONNECT:
        if (n >= static_cast<ssize_t>(sizeof(DisconnectPacket)))
          this->HandleClientDisconnect(
              reinterpret_cast<DisconnectPacket *>(buf)->clientId);
        break;
      case PacketType::HEARTBEAT:
        if (n >= static_cast<ssize_t>(sizeof(HeartbeatPacket))) {
          auto *hb = reinterpret_cast<HeartbeatPacket *>(buf);
          for (auto &c : this->clients) {
            if (c.clientId == hb->senderId) {
              c.lastSeen = static_cast<uint64_t>(time(nullptr));
              break;
            }
          }
        }
        break;
      default:
        break;
      }
    } else if (this->mode == TerminalMode::Client) {
      switch (hdr->type) {
      case PacketType::TERMINAL_DATA:
        if (n >= static_cast<ssize_t>(offsetof(TerminalDataPacket, data) + 1))
          this->HandleHostData(*reinterpret_cast<TerminalDataPacket *>(buf));
        break;
      case PacketType::TERMINAL_RESIZE:
        if (n >= static_cast<ssize_t>(sizeof(TerminalResizePacket)))
          this->HandleHostResize(
              *reinterpret_cast<TerminalResizePacket *>(buf));
        break;
      case PacketType::DISCONNECT:
        fprintf(stderr, "\r\n[Client] Host bağlantıyı kapattı.\r\n");
        this->running = false;
        break;
      default:
        break;
      }
    }
  }
}

void Terminal::Broadcast(const void *data, size_t size, uint8_t exclude_id) {
  for (const auto &client : this->clients) {
    if (client.clientId != exclude_id)
      this->connection.SendTo(client.ip, client.port, data, size);
  }
}

void Terminal::HandleJoinRequest(const std::string &ip, uint16_t port,
                                 const JoinRequestPacket &pkt) {
  if (!this->accepting_clients) {
    JoinRefusePacket refuse{};
    refuse.type = PacketType::JOIN_REFUSE;
    refuse.reason = RefuseReason::ROOM_FULL;
    this->connection.SendTo(ip, port, &refuse, sizeof(refuse));
    return;
  }

  if (pkt.protocolVersion != CPPSHARE_PROTOCOL_VERSION) {
    JoinRefusePacket refuse{};
    refuse.type = PacketType::JOIN_REFUSE;
    refuse.reason = RefuseReason::VERSION_MISMATCH;
    this->connection.SendTo(ip, port, &refuse, sizeof(refuse));
    return;
  }
  for (const auto &c : this->clients) {
    if (c.ip == ip && c.port == port) {
      JoinAcceptPacket accept{};
      accept.type = PacketType::JOIN_ACCEPT;
      accept.assignedClientId = c.clientId;
      struct winsize ws{};
      if (ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == 0) {
        accept.rows = ws.ws_row;
        accept.cols = ws.ws_col;
      }
      for (int burst = 0; burst < 3; burst++) {
        this->connection.SendTo(ip, port, &accept, sizeof(accept));
        usleep(5000);
      }
      return;
    }
  }
  PeerInfo peer;
  peer.ip = ip;
  peer.port = port;
  peer.clientId = this->next_client_id++;
  peer.lastSeen = static_cast<uint64_t>(time(nullptr));
  this->clients.push_back(peer);
  JoinAcceptPacket accept{};
  accept.type = PacketType::JOIN_ACCEPT;
  accept.assignedClientId = peer.clientId;
  struct winsize ws{};
  if (ioctl(STDIN_FILENO, TIOCGWINSZ, &ws) == 0) {
    accept.rows = ws.ws_row;
    accept.cols = ws.ws_col;
  }
  for (int burst = 0; burst < 3; burst++) {
    this->connection.SendTo(ip, port, &accept, sizeof(accept));
    usleep(5000);
  }
  fprintf(stderr,
          "\r\n[Host] Yeni client bağlandı: %s:%u (id=%u). Toplam: %zu\r\n",
          ip.c_str(), port, peer.clientId, this->clients.size());
}

void Terminal::HandleClientData(const std::string &, uint16_t,
                                const TerminalDataPacket &pkt) {
  if (pkt.dataLength == 0 || pkt.dataLength > CPPSHARE_MAX_DATA_SIZE)
    return;
  if (this->fd >= 0)
    write(this->fd, pkt.data, pkt.dataLength);
}

void Terminal::HandleClientDisconnect(uint8_t client_id) {
  for (auto it = this->clients.begin(); it != this->clients.end(); ++it) {
    if (it->clientId == client_id) {
      fprintf(stderr, "\r\n[Host] Client %u ayrıldı.\r\n", client_id);
      this->clients.erase(it);
      break;
    }
  }
}

void Terminal::HandleHostData(const TerminalDataPacket &pkt) {
  if (pkt.dataLength == 0 || pkt.dataLength > CPPSHARE_MAX_DATA_SIZE)
    return;
  write(STDOUT_FILENO, pkt.data, pkt.dataLength);
}

void Terminal::HandleHostResize(const TerminalResizePacket &pkt) {
  fprintf(stderr, "\033[8;%d;%dt", pkt.rows, pkt.cols);
}

void Terminal::EventPoll() {
  this->running = true;
  while (this->running) {
    EventType ev = this->event_bus.Listen();
    switch (ev) {
    case EventType::WriteLocal:
      this->Write();
      break;
    case EventType::ReadLocal:
      this->Read();
      break;
    case EventType::NetworkRead:
      this->HandleNetwork();
      break;
    case EventType::WindowResize:
      this->HandleResize();
      break;
    case EventType::Hangup:
    case EventType::Error:
      this->running = false;
      break;
    default:
      break;
    }
  }
}

void Terminal::Stop() {
  this->running = false;
  if (this->mode == TerminalMode::Client && this->connection.IsOpen()) {
    DisconnectPacket pkt{};
    pkt.type = PacketType::DISCONNECT;
    pkt.clientId = this->my_client_id;
    this->connection.SendTo(this->host_ip, this->host_port, &pkt, sizeof(pkt));
  } else if (this->mode == TerminalMode::Host && this->connection.IsOpen()) {
    DisconnectPacket pkt{};
    pkt.type = PacketType::DISCONNECT;
    pkt.clientId = 0;
    this->Broadcast(&pkt, sizeof(pkt));
  }
  if (this->child_pid > 0)
    kill(this->child_pid, SIGTERM);
}

Terminal::~Terminal() {
  EmergencyTerminalRestore();
  this->connection.Close();
  if (this->child_pid > 0) {
    kill(this->child_pid, SIGTERM);
    int status;
    waitpid(this->child_pid, &status, WNOHANG);
    this->child_pid = -1;
  }
  if (this->fd >= 0) {
    close(this->fd);
    this->fd = -1;
  }
}

void Terminal::SetAcceptingClients(bool accepting) {
  this->accepting_clients = accepting;
}

const std::vector<PeerInfo> &Terminal::GetClients() const {
  return this->clients;
}

size_t Terminal::GetClientCount() const { return this->clients.size(); }
