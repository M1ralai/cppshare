#include "network/connection.hpp"
#include "network/payload.hpp"
#include "network/room_code.hpp"
#include "network/stun.hpp"
#include "network/upnp.hpp"
#include "terminal/terminal.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ifaddrs.h>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <vector>

static std::string GetLocalIP() {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd >= 0) {
    struct sockaddr_in target {};
    target.sin_family = AF_INET;
    target.sin_port = htons(80);
    inet_pton(AF_INET, "8.8.8.8", &target.sin_addr);
    if (connect(fd, (struct sockaddr *)&target, sizeof(target)) == 0) {
      struct sockaddr_in name {};
      socklen_t namelen = sizeof(name);
      if (getsockname(fd, (struct sockaddr *)&name, &namelen) == 0) {
        char buf[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &name.sin_addr, buf, sizeof(buf));
        close(fd);
        return std::string(buf);
      }
    }
    close(fd);
  }

  struct ifaddrs *ifaddr = nullptr;
  if (getifaddrs(&ifaddr) == -1) {
    return "127.0.0.1";
  }

  std::string localIp = "127.0.0.1";
  for (struct ifaddrs *ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
      continue;

    char host[INET_ADDRSTRLEN];
    auto *sa = reinterpret_cast<struct sockaddr_in *>(ifa->ifa_addr);
    inet_ntop(AF_INET, &(sa->sin_addr), host, INET_ADDRSTRLEN);
    std::string ipStr(host);

    if (ipStr != "127.0.0.1") {
      localIp = ipStr;
      break;
    }
  }

  freeifaddrs(ifaddr);
  return localIp;
}

struct RawModeScope {
  struct termios orig{};
  bool active{false};

  RawModeScope() {
    if (tcgetattr(STDIN_FILENO, &orig) == 0) {
      struct termios raw = orig;
      cfmakeraw(&raw);
      tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
      active = true;
    }
  }

  ~RawModeScope() {
    if (active) {
      tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig);
      active = false;
    }
  }
};

static void RenderHostLobby(const std::string &roomCode, const std::string &ip,
                            uint16_t port,
                            const std::vector<PeerInfo> &clients) {
  std::string out = "\033[2J\033[H";
  out += "\033[1;36m========================================================"
         "\033[0m\r\n";
  out += "\033[1;37m                 CPPSHARE HOST LOBISI                  "
         "\033[0m\r\n";
  out += "\033[1;36m========================================================"
         "\033[0m\r\n";
  if (!roomCode.empty()) {
    out +=
        " Arkadasina verecegin ODA KODU: \033[1;32m" + roomCode + "\033[0m\r\n";
  }
  out += " Yerel / Public Adres         : \033[1;33m" + ip + ":" +
         std::to_string(port) + "\033[0m\r\n";
  out += "\033[1;36m--------------------------------------------------------"
         "\033[0m\r\n";
  out += " Bagli Kullanicilar (" + std::to_string(clients.size()) + "):\r\n";
  if (clients.empty()) {
    out += "   \033[2m(Henuz baglanan kullanici yok, bekleniyor...)\033[0m\r\n";
  } else {
    for (size_t i = 0; i < clients.size(); i++) {
      out += "   \033[1;32m[" + std::to_string(i + 1) + "]\033[0m " +
             clients[i].ip + ":" + std::to_string(clients[i].port) + " (ID #" +
             std::to_string(clients[i].clientId) + ")\r\n";
    }
  }
  out += "\033[1;36m========================================================"
         "\033[0m\r\n";
  out += " [ENTER]  Oturumu Baslat (Yeni baglantilar kilitlenir)\r\n";
  out += " [Q]      Iptal / Geri Don\r\n";
  out += "\033[1;36m========================================================"
         "\033[0m\r\n";

  write(STDOUT_FILENO, out.data(), out.size());
}

static void HostLobby(uint16_t preferred_port = 9000,
                      bool skip_network_choice = false) {
  std::string localIp = GetLocalIP();
  uint16_t port = preferred_port;

  int netType = 1;
  if (!skip_network_choice) {
    std::cout << "\n\033[1;36mBaglanti Turu Secin:\033[0m\n";
    std::cout << " [1] Yerel Ag / LAN (Ayni Wi-Fi / Localhost)\n";
    std::cout << " [2] Internet / Dunya Geneli (UPnP Otomatik Port / STUN)\n";
    std::cout << " Secim [1-2, Varsayilan: 1]: ";

    std::string line;
    std::getline(std::cin, line);
    if (!line.empty() && line[0] == '2') {
      netType = 2;
    }
  }

  Connection listener;
  while (!listener.Bind(port) && port < preferred_port + 20) {
    port++;
  }
  if (!listener.IsOpen()) {
    std::cerr << "[-] Port baglanamadi!\n";
    return;
  }
  listener.SetNonBlocking(true);

  std::string roomIp = localIp;
  uint16_t roomPort = port;
  bool upnp_active = false;

  if (netType == 2) {
    std::cout << "\n[*] Modeme UPnP port acma istegi gonderiliyor...\n";
    std::string upnpIp;
    if (UPnP::ForwardPort(port, localIp, upnpIp) && !upnpIp.empty()) {
      if (listener.GetLocalPort() != port) {
        listener.Bind(port);
        listener.SetNonBlocking(true);
      }
      roomIp = upnpIp;
      roomPort = port;
      upnp_active = true;
      std::cout << "[+] BASARILI! Modemden UDP " << port
                << " portu otomatik acildi! (WAN IP: " << upnpIp << ")\n";
    } else {
      std::cout << "[-] Modem UPnP'ye izin vermedi, Google STUN deneniyor...\n";
      std::string pubIp;
      uint16_t pubPort = 0;
      if (StunClient::GetPublicEndpoint(listener, pubIp, pubPort)) {
        roomIp = pubIp;
        roomPort = port;
        std::cout << "[+] Dis IP: " << pubIp << " | Port: " << port << "\n";
      } else {
        std::cout << "[-] STUN basarisiz, yerel ag IP'si kullanilacak.\n";
      }
    }
  }

  std::string roomCode = RoomCode::Encode(roomIp, roomPort);
  std::vector<PeerInfo> connected_clients;
  uint8_t next_id = 1;
  bool start_session = false;

  {
    RawModeScope raw;
    RenderHostLobby(roomCode, roomIp, roomPort, connected_clients);

    auto lastKeepAlive = std::chrono::steady_clock::now();

    while (true) {
      if (netType == 2) {
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::seconds>(now -
                                                             lastKeepAlive)
                .count() >= 2) {
          lastKeepAlive = now;
          uint8_t dummy = 0;
          listener.SendTo("stun.l.google.com", 19302, &dummy, 1);
        }
      }

      uint8_t buf[1024];
      std::string senderIp;
      uint16_t senderPort = 0;
      bool state_changed = false;

      while (true) {
        ssize_t n =
            listener.ReceiveFrom(buf, sizeof(buf), senderIp, senderPort);
        if (n <= 0)
          break;

        if (n >= static_cast<ssize_t>(sizeof(JoinRequestPacket))) {
          auto *req = reinterpret_cast<JoinRequestPacket *>(buf);
          if (req->type == PacketType::JOIN_REQUEST) {
            if (req->protocolVersion != CPPSHARE_PROTOCOL_VERSION) {
              JoinRefusePacket refuse{PacketType::JOIN_REFUSE,
                                      RefuseReason::VERSION_MISMATCH};
              listener.SendTo(senderIp, senderPort, &refuse, sizeof(refuse));
              continue;
            }

            bool found = false;
            uint8_t existing_id = 0;
            for (const auto &c : connected_clients) {
              if (c.ip == senderIp && c.port == senderPort) {
                found = true;
                existing_id = c.clientId;
                break;
              }
            }

            struct winsize ws{};
            ioctl(STDIN_FILENO, TIOCGWINSZ, &ws);

            if (found) {
              JoinAcceptPacket accept{PacketType::JOIN_ACCEPT, existing_id,
                                      ws.ws_row, ws.ws_col};
              for (int burst = 0; burst < 3; burst++) {
                listener.SendTo(senderIp, senderPort, &accept, sizeof(accept));
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
              }
            } else {
              PeerInfo peer;
              peer.ip = senderIp;
              peer.port = senderPort;
              peer.clientId = next_id++;
              peer.lastSeen = static_cast<uint64_t>(time(nullptr));
              connected_clients.push_back(peer);

              JoinAcceptPacket accept{PacketType::JOIN_ACCEPT, peer.clientId,
                                      ws.ws_row, ws.ws_col};
              for (int burst = 0; burst < 3; burst++) {
                listener.SendTo(senderIp, senderPort, &accept, sizeof(accept));
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
              }
              state_changed = true;
            }
          }
        }
      }

      if (state_changed) {
        RenderHostLobby(roomCode, roomIp, roomPort, connected_clients);
      }

      struct pollfd pfd;
      pfd.fd = STDIN_FILENO;
      pfd.events = POLLIN;
      int ret = poll(&pfd, 1, 50);
      if (ret > 0 && (pfd.revents & POLLIN)) {
        char ch = 0;
        if (read(STDIN_FILENO, &ch, 1) > 0) {
          if (ch == '\n' || ch == '\r') {
            start_session = true;
            break;
          } else if (ch == 'q' || ch == 'Q' || ch == 0x03) {
            start_session = false;
            break;
          }
        }
      }
    }

    if (!start_session) {
      DisconnectPacket disc{PacketType::DISCONNECT, 0};
      for (const auto &c : connected_clients) {
        listener.SendTo(c.ip, c.port, &disc, sizeof(disc));
      }
      if (upnp_active) {
        UPnP::RemovePort(port);
      }
      return;
    }
  }

  listener.Close();

  write(STDOUT_FILENO, "\033[2J\033[H", 7);
  Terminal terminal(port, connected_clients, false);
  terminal.EventPoll();

  if (upnp_active) {
    UPnP::RemovePort(port);
  }
}

static void JoinLobby(const std::string &preset_target = "") {
  std::string target = preset_target;
  if (target.empty()) {
    std::cout
        << "\n\033[1;36m========================================\033[0m\n";
    std::cout << "\033[1;37m        CPPSHARE ODAYA KATIL (JOIN)     \033[0m\n";
    std::cout << "\033[1;36m========================================\033[0m\n";
    std::cout << "Oda Kodunu veya IP:Port Girin (Orn: wKgB-Ih-Q veya "
                 "127.0.0.1:9000): ";
    std::getline(std::cin, target);
    if (target.empty())
      return;
  }

  std::string host_ip;
  uint16_t host_port = 0;

  RoomAddress addr;
  if (RoomCode::Decode(target, addr)) {
    host_ip = addr.ip;
    host_port = addr.port;
  } else {
    auto colon = target.find(':');
    if (colon != std::string::npos) {
      host_ip = target.substr(0, colon);
      host_port =
          static_cast<uint16_t>(std::atoi(target.substr(colon + 1).c_str()));
    } else {
      std::cerr << "[-] Gecersiz oda kodu veya IP:Port formati!\n";
      return;
    }
  }

  uint16_t local_port = static_cast<uint16_t>(10000 + (getpid() % 40000));
  std::cout << "[*] Hedef: " << host_ip << ":" << host_port << "\n";
  std::cout << "[*] Baglanti kuruluyor...\n";

  write(STDOUT_FILENO, "\033[2J\033[H", 7);
  Terminal terminal(host_ip, host_port, local_port);
  terminal.EventPoll();
}

int main(int argc, char *argv[]) {
  if (argc >= 2) {
    if (std::strcmp(argv[1], "host") == 0) {
      uint16_t port = 9000;
      if (argc >= 3) {
        port = static_cast<uint16_t>(std::atoi(argv[2]));
      }
      HostLobby(port, false);
      return 0;
    } else if (std::strcmp(argv[1], "join") == 0) {
      if (argc < 3) {
        std::cerr << "Kullanim: " << argv[0] << " join <oda_kodu|ip:port>\n";
        return 1;
      }
      JoinLobby(argv[2]);
      return 0;
    } else if (std::strcmp(argv[1], "local") == 0) {
      Terminal terminal;
      terminal.EventPoll();
      return 0;
    }
  }

  while (true) {
    std::cout << "\033[2J\033[H";
    std::cout << "\033[1;36m========================================\033[0m\n";
    std::cout << "\033[1;37m        CPPSHARE (TERMINAL SHARE)       \033[0m\n";
    std::cout << "\033[1;36m========================================\033[0m\n";
    std::cout << " [1] Oda Kur (Host - Master)\n";
    std::cout << " [2] Odaya Katil (Join - Client)\n";
    std::cout << " [3] Yerel Terminal (Standalone)\n";
    std::cout << " [q] Cikis\n";
    std::cout << "\033[1;36m========================================\033[0m\n";
    std::cout << " Seciminiz [1-3/q]: ";

    std::string choice;
    if (!std::getline(std::cin, choice)) {
      break;
    }

    if (choice == "1") {
      HostLobby(9000, false);
      break;
    } else if (choice == "2") {
      JoinLobby("");
      break;
    } else if (choice == "3") {
      write(STDOUT_FILENO, "\033[2J\033[H", 7);
      Terminal terminal;
      terminal.EventPoll();
      break;
    } else if (choice == "q" || choice == "Q") {
      std::cout << "Gorusmek uzere!\n";
      break;
    }
  }

  return 0;
}
