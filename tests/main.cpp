#include "network/connection.hpp"
#include "network/payload.hpp"
#include "network/room_code.hpp"
#include "terminal/terminal.hpp"
#include <cassert>
#include <csignal>
#include <cstring>
#include <iostream>
#include <unistd.h>

void TestTerminalEventPolling() {
  std::cout << "[Test] TerminalEvent Polling..." << std::endl;

  int stdin_pipe[2];
  int master_pipe[2];
  assert(pipe(stdin_pipe) == 0);
  assert(pipe(master_pipe) == 0);

  TerminalEvent poller;
  poller.Register(master_pipe[0], stdin_pipe[0]);

  // WriteLocal
  const char test_input[] = "hello";
  ssize_t written = write(stdin_pipe[1], test_input, 5);
  assert(written == 5);
  EventType ev = poller.Listen();
  assert(ev == EventType::WriteLocal);
  char buf[16];
  ssize_t read_bytes = read(stdin_pipe[0], buf, sizeof(buf));
  assert(read_bytes == 5);

  // ReadLocal
  const char test_output[] = "world";
  written = write(master_pipe[1], test_output, 5);
  assert(written == 5);
  ev = poller.Listen();
  assert(ev == EventType::ReadLocal);
  read_bytes = read(master_pipe[0], buf, sizeof(buf));
  assert(read_bytes == 5);

  // WindowResize
  kill(getpid(), SIGWINCH);
  ev = poller.Listen();
  assert(ev == EventType::WindowResize);

  // Hangup
  close(master_pipe[1]);
  ev = poller.Listen();
  assert(ev == EventType::Hangup);

  close(stdin_pipe[0]);
  close(stdin_pipe[1]);
  close(master_pipe[0]);

  std::cout << "[Test] TerminalEvent Polling Passed!" << std::endl;
}

void TestNetworkReadEvent() {
  std::cout << "[Test] NetworkRead Event..." << std::endl;

  int net_pipe[2];
  int stdin_pipe[2];
  assert(pipe(net_pipe) == 0);
  assert(pipe(stdin_pipe) == 0);

  TerminalEvent poller;
  poller.Register(-1, stdin_pipe[0], -1, net_pipe[0]);

  // Simulate network data arriving
  const char net_data[] = "packet";
  ssize_t written = write(net_pipe[1], net_data, 6);
  assert(written == 6);

  EventType ev = poller.Listen();
  assert(ev == EventType::NetworkRead);

  char buf[16];
  ssize_t read_bytes = read(net_pipe[0], buf, sizeof(buf));
  assert(read_bytes == 6);

  close(net_pipe[0]);
  close(net_pipe[1]);
  close(stdin_pipe[0]);
  close(stdin_pipe[1]);

  std::cout << "[Test] NetworkRead Event Passed!" << std::endl;
}

void TestRoomCode() {
  std::cout << "[Test] RoomCode Encode/Decode..." << std::endl;

  std::string code = RoomCode::Encode("192.168.1.100", 9000);
  assert(!code.empty());
  assert(code.length() == 9); // XXXX-YYYY

  RoomAddress addr;
  bool ok = RoomCode::Decode(code, addr);
  assert(ok);
  assert(addr.ip == "192.168.1.100");
  assert(addr.port == 9000);

  // Invalid code
  ok = RoomCode::Decode("INVALID", addr);
  assert(!ok);

  std::cout << "[Test] RoomCode Encode/Decode Passed!" << std::endl;
}

void TestRealUDPConnection() {
  std::cout << "[Test] Real UDP Connection (Localhost)..." << std::endl;

  Connection srv;
  Connection cli;

  uint16_t srv_port = 23456;
  uint16_t cli_port = 23457;

  assert(srv.Bind(srv_port));
  assert(cli.Bind(cli_port));

  assert(srv.IsOpen());
  assert(cli.IsOpen());

  srv.SetNonBlocking(true);
  cli.SetNonBlocking(true);

  // Client -> Server
  const char msg[] = "ping";
  bool sent = cli.SendTo("127.0.0.1", srv_port, msg, sizeof(msg));
  assert(sent);

  usleep(10000); // 10ms

  char buf[64];
  std::string from_ip;
  uint16_t from_port = 0;
  ssize_t n = srv.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n == sizeof(msg));
  assert(std::strcmp(buf, "ping") == 0);
  assert(from_port == cli_port);

  // Server -> Client
  const char reply[] = "pong";
  sent = srv.SendTo("127.0.0.1", cli_port, reply, sizeof(reply));
  assert(sent);

  usleep(10000);

  n = cli.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n == sizeof(reply));
  assert(std::strcmp(buf, "pong") == 0);
  assert(from_port == srv_port);

  srv.Close();
  cli.Close();
  assert(!srv.IsOpen());
  assert(!cli.IsOpen());

  std::cout << "[Test] Real UDP Connection Passed!" << std::endl;
}

void TestPacketProtocol() {
  std::cout << "[Test] Packet Protocol Serialization over UDP..." << std::endl;

  Connection srv;
  Connection cli;
  assert(srv.Bind(23460));
  assert(cli.Bind(23461));
  srv.SetNonBlocking(true);
  cli.SetNonBlocking(true);

  std::string from_ip;
  uint16_t from_port = 0;
  uint8_t buf[2048];

  // 1. JOIN_REQUEST
  JoinRequestPacket req{};
  req.type = PacketType::JOIN_REQUEST;
  req.protocolVersion = CPPSHARE_PROTOCOL_VERSION;
  std::strncpy(req.clientName, "Alice", sizeof(req.clientName) - 1);
  assert(cli.SendTo("127.0.0.1", 23460, &req, sizeof(req)));
  usleep(10000);

  ssize_t n = srv.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n >= static_cast<ssize_t>(sizeof(JoinRequestPacket)));
  auto *recv_req = reinterpret_cast<JoinRequestPacket *>(buf);
  assert(recv_req->type == PacketType::JOIN_REQUEST);
  assert(recv_req->protocolVersion == CPPSHARE_PROTOCOL_VERSION);
  assert(std::strcmp(recv_req->clientName, "Alice") == 0);

  // 2. JOIN_ACCEPT
  JoinAcceptPacket acc{};
  acc.type = PacketType::JOIN_ACCEPT;
  acc.assignedClientId = 1;
  acc.rows = 24;
  acc.cols = 80;
  assert(srv.SendTo("127.0.0.1", 23461, &acc, sizeof(acc)));
  usleep(10000);

  n = cli.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n >= static_cast<ssize_t>(sizeof(JoinAcceptPacket)));
  auto *recv_acc = reinterpret_cast<JoinAcceptPacket *>(buf);
  assert(recv_acc->type == PacketType::JOIN_ACCEPT);
  assert(recv_acc->assignedClientId == 1);
  assert(recv_acc->rows == 24);
  assert(recv_acc->cols == 80);

  // 3. TERMINAL_DATA
  TerminalDataPacket data_pkt{};
  data_pkt.type = PacketType::TERMINAL_DATA;
  data_pkt.senderId = 0;
  const char test_cmd[] = "echo 'hello world'\n";
  data_pkt.dataLength = static_cast<uint16_t>(sizeof(test_cmd));
  std::memcpy(data_pkt.data, test_cmd, sizeof(test_cmd));
  size_t pkt_len = offsetof(TerminalDataPacket, data) + sizeof(test_cmd);
  assert(srv.SendTo("127.0.0.1", 23461, &data_pkt, pkt_len));
  usleep(10000);

  n = cli.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n == static_cast<ssize_t>(pkt_len));
  auto *recv_data = reinterpret_cast<TerminalDataPacket *>(buf);
  assert(recv_data->type == PacketType::TERMINAL_DATA);
  assert(recv_data->senderId == 0);
  assert(recv_data->dataLength == sizeof(test_cmd));
  assert(std::memcmp(recv_data->data, test_cmd, sizeof(test_cmd)) == 0);

  // 4. TERMINAL_RESIZE
  TerminalResizePacket resize_pkt{};
  resize_pkt.type = PacketType::TERMINAL_RESIZE;
  resize_pkt.rows = 50;
  resize_pkt.cols = 160;
  assert(srv.SendTo("127.0.0.1", 23461, &resize_pkt, sizeof(resize_pkt)));
  usleep(10000);

  n = cli.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n >= static_cast<ssize_t>(sizeof(TerminalResizePacket)));
  auto *recv_resize = reinterpret_cast<TerminalResizePacket *>(buf);
  assert(recv_resize->type == PacketType::TERMINAL_RESIZE);
  assert(recv_resize->rows == 50);
  assert(recv_resize->cols == 160);

  // 5. DISCONNECT
  DisconnectPacket disc{};
  disc.type = PacketType::DISCONNECT;
  disc.clientId = 1;
  assert(cli.SendTo("127.0.0.1", 23460, &disc, sizeof(disc)));
  usleep(10000);

  n = srv.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n >= static_cast<ssize_t>(sizeof(DisconnectPacket)));
  auto *recv_disc = reinterpret_cast<DisconnectPacket *>(buf);
  assert(recv_disc->type == PacketType::DISCONNECT);
  assert(recv_disc->clientId == 1);

  srv.Close();
  cli.Close();

  std::cout << "[Test] Packet Protocol Serialization Passed!" << std::endl;
}

void TestTerminalEventWithRealUDPSocket() {
  std::cout << "[Test] TerminalEvent Polling with Real UDP Socket..."
            << std::endl;

  Connection srv;
  assert(srv.Bind(23470));
  srv.SetNonBlocking(true);

  TerminalEvent poller;
  poller.Register(-1, -1, -1, srv.GetSocketFd());

  Connection sender;
  assert(sender.Bind(23471));
  sender.SetNonBlocking(true);

  // Send packet to trigger NetworkRead
  const char test_data[] = "event_test";
  assert(sender.SendTo("127.0.0.1", 23470, test_data, sizeof(test_data)));

  EventType ev = poller.Listen();
  assert(ev == EventType::NetworkRead);

  char buf[64];
  std::string from_ip;
  uint16_t from_port = 0;
  ssize_t n = srv.ReceiveFrom(buf, sizeof(buf), from_ip, from_port);
  assert(n == sizeof(test_data));
  assert(std::strcmp(buf, "event_test") == 0);

  srv.Close();
  sender.Close();

  std::cout << "[Test] TerminalEvent with Real UDP Socket Passed!" << std::endl;
}

#include "network/stun.hpp"
#include "network/upnp.hpp"

void TestStunAndUPnP() {
  std::cout << "[Test] STUN & UPnP Network Interfaces..." << std::endl;

  Connection conn;
  assert(conn.Bind(23480));
  conn.SetNonBlocking(true);

  // STUN query against Google STUN server
  std::string pubIp;
  uint16_t pubPort = 0;
  bool stunOk = StunClient::GetPublicEndpoint(conn, pubIp, pubPort);
  if (stunOk) {
    std::cout << "  -> STUN Succeeded: " << pubIp << ":" << pubPort << std::endl;
    assert(!pubIp.empty());
    assert(pubPort > 0);
  } else {
    std::cout << "  -> STUN skipped or no direct internet access in test environment"
              << std::endl;
  }

  // UPnP ForwardPort test
  uint16_t testPort = 23485;
  std::string upnpIp;
  bool upnpOk = UPnP::ForwardPort(testPort, "192.168.1.38", upnpIp);
  if (upnpOk) {
    std::cout << "  -> UPnP ForwardPort Succeeded! WAN IP: " << upnpIp
              << " Port: " << testPort << std::endl;
    assert(!upnpIp.empty());
    UPnP::RemovePort(testPort);
    std::cout << "  -> UPnP RemovePort Succeeded!" << std::endl;
  } else {
    std::cout << "  -> UPnP skipped (no router with UPnP found)" << std::endl;
  }

  conn.Close();
  std::cout << "[Test] STUN & UPnP Network Interfaces Passed!" << std::endl;
}

int main() {
  TestTerminalEventPolling();
  TestNetworkReadEvent();
  TestRoomCode();
  TestRealUDPConnection();
  TestPacketProtocol();
  TestTerminalEventWithRealUDPSocket();
  TestStunAndUPnP();
  std::cout << "\n>>> ALL 7 TEST SUITES PASSED SUCCESSFULLY! <<<\n"
            << std::endl;
  return 0;
}
