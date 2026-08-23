#include "network/upnp.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cstring>
#include <iostream>
#include <netdb.h>
#include <sstream>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

#define SSDP_IP "239.255.255.250"
#define SSDP_PORT 1900

static std::string g_controlUrl = "";
static std::string g_controlHost = "";
static uint16_t g_controlPort = 0;
static std::string g_serviceType = "";

static std::string HttpGet(const std::string &host, uint16_t port,
                           const std::string &path) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return "";

  struct hostent *server = gethostbyname(host.c_str());
  if (!server) {
    close(fd);
    return "";
  }

  struct sockaddr_in servAddr {};
  servAddr.sin_family = AF_INET;
  std::memcpy(&servAddr.sin_addr.s_addr, server->h_addr, server->h_length);
  servAddr.sin_port = htons(port);

  struct timeval tv {
    2, 0
  };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  if (connect(fd, (struct sockaddr *)&servAddr, sizeof(servAddr)) < 0) {
    close(fd);
    return "";
  }

  std::ostringstream ss;
  ss << "GET " << path << " HTTP/1.1\r\n";
  ss << "Host: " << host << ":" << port << "\r\n";
  ss << "User-Agent: cppshare/1.0 UPnP/1.0\r\n";
  ss << "Connection: close\r\n\r\n";

  std::string req = ss.str();
  send(fd, req.c_str(), req.length(), 0);

  std::string response;
  char buffer[4096];
  ssize_t bytes = 0;
  while ((bytes = recv(fd, buffer, sizeof(buffer) - 1, 0)) > 0) {
    buffer[bytes] = '\0';
    response += buffer;
  }
  close(fd);
  return response;
}

static std::string HttpPost(const std::string &host, uint16_t port,
                            const std::string &path,
                            const std::string &soapAction,
                            const std::string &body) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return "";

  struct hostent *server = gethostbyname(host.c_str());
  if (!server) {
    close(fd);
    return "";
  }

  struct sockaddr_in servAddr {};
  servAddr.sin_family = AF_INET;
  std::memcpy(&servAddr.sin_addr.s_addr, server->h_addr, server->h_length);
  servAddr.sin_port = htons(port);

  struct timeval tv {
    2, 0
  };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

  if (connect(fd, (struct sockaddr *)&servAddr, sizeof(servAddr)) < 0) {
    close(fd);
    return "";
  }

  std::ostringstream ss;
  ss << "POST " << path << " HTTP/1.1\r\n";
  ss << "Host: " << host << ":" << port << "\r\n";
  ss << "User-Agent: cppshare/1.0 UPnP/1.0\r\n";
  ss << "Content-Type: text/xml; charset=\"utf-8\"\r\n";
  ss << "SOAPAction: \"" << soapAction << "\"\r\n";
  ss << "Content-Length: " << body.length() << "\r\n";
  ss << "Connection: close\r\n\r\n";
  ss << body;

  std::string req = ss.str();
  send(fd, req.c_str(), req.length(), 0);

  std::string response;
  char buffer[4096];
  ssize_t bytes = 0;
  while ((bytes = recv(fd, buffer, sizeof(buffer) - 1, 0)) > 0) {
    buffer[bytes] = '\0';
    response += buffer;
  }

  close(fd);
  return response;
}

static bool ParseXmlTag(const std::string &xml, const std::string &tag,
                        std::string &outValue) {
  std::string openTag = "<" + tag + ">";
  std::string closeTag = "</" + tag + ">";
  size_t start = xml.find(openTag);
  if (start == std::string::npos)
    return false;
  start += openTag.length();
  size_t end = xml.find(closeTag, start);
  if (end == std::string::npos)
    return false;
  outValue = xml.substr(start, end - start);
  return true;
}

static bool DiscoverRouterAndService(std::string &outHost, uint16_t &outPort,
                                     std::string &outControlUrl,
                                     std::string &outServiceType) {
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return false;

  struct timeval tv {
    2, 0
  };
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

  int broadcast = 1;
  setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast));

  std::string ssdpMsg =
      "M-SEARCH * HTTP/1.1\r\n"
      "HOST: 239.255.255.250:1900\r\n"
      "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
      "MAN: \"ssdp:discover\"\r\n"
      "MX: 2\r\n\r\n";

  struct sockaddr_in destAddr {};
  destAddr.sin_family = AF_INET;
  destAddr.sin_port = htons(SSDP_PORT);
  inet_pton(AF_INET, SSDP_IP, &destAddr.sin_addr);

  sendto(fd, ssdpMsg.c_str(), ssdpMsg.length(), 0,
         (struct sockaddr *)&destAddr, sizeof(destAddr));

  const char *commonGateways[] = {"192.168.1.1", "192.168.0.1", "192.168.2.1",
                                  "10.0.0.1"};
  for (const char *gw : commonGateways) {
    struct sockaddr_in gwAddr {};
    gwAddr.sin_family = AF_INET;
    gwAddr.sin_port = htons(SSDP_PORT);
    inet_pton(AF_INET, gw, &gwAddr.sin_addr);
    sendto(fd, ssdpMsg.c_str(), ssdpMsg.length(), 0,
           (struct sockaddr *)&gwAddr, sizeof(gwAddr));
  }

  char buffer[4096];
  struct sockaddr_in senderAddr {};
  socklen_t addrLen = sizeof(senderAddr);

  ssize_t bytes = recvfrom(fd, buffer, sizeof(buffer) - 1, 0,
                           (struct sockaddr *)&senderAddr, &addrLen);
  close(fd);

  if (bytes <= 0)
    return false;

  buffer[bytes] = '\0';
  std::string resp(buffer);

  size_t locPos = resp.find("LOCATION:");
  if (locPos == std::string::npos) {
    locPos = resp.find("location:");
  }
  if (locPos == std::string::npos) {
    locPos = resp.find("Location:");
  }
  if (locPos == std::string::npos)
    return false;

  size_t start = resp.find("http://", locPos);
  if (start == std::string::npos)
    return false;
  start += 7;

  size_t end = resp.find("\r\n", start);
  std::string fullUrl = resp.substr(start, end - start);

  std::string host;
  uint16_t port = 80;
  std::string descPath;

  size_t colon = fullUrl.find(':');
  size_t slash = fullUrl.find('/');

  if (colon != std::string::npos && slash != std::string::npos &&
      colon < slash) {
    host = fullUrl.substr(0, colon);
    port = static_cast<uint16_t>(
        std::stoi(fullUrl.substr(colon + 1, slash - colon - 1)));
    descPath = fullUrl.substr(slash);
  } else if (slash != std::string::npos) {
    host = fullUrl.substr(0, slash);
    descPath = fullUrl.substr(slash);
  } else {
    return false;
  }

  std::string descXml = HttpGet(host, port, descPath);
  if (descXml.empty())
    return false;

  const std::vector<std::string> candidateServices = {
      "urn:schemas-upnp-org:service:WANPPPConnection:1",
      "urn:schemas-upnp-org:service:WANIPConnection:1",
      "urn:schemas-upnp-org:service:WANIPConnection:2",
      "urn:schemas-upnp-org:service:WANPPPConnection:2"};

  for (const auto &st : candidateServices) {
    size_t stPos = descXml.find(st);
    if (stPos != std::string::npos) {
      size_t svcStart = descXml.rfind("<service>", stPos);
      size_t svcEnd = descXml.find("</service>", stPos);
      if (svcStart != std::string::npos && svcEnd != std::string::npos) {
        std::string svcBlock = descXml.substr(svcStart, svcEnd - svcStart);
        std::string ctrlUrl;
        if (ParseXmlTag(svcBlock, "controlURL", ctrlUrl)) {
          if (!ctrlUrl.empty() && ctrlUrl[0] != '/') {
            ctrlUrl = "/" + ctrlUrl;
          }
          outHost = host;
          outPort = port;
          outControlUrl = ctrlUrl;
          outServiceType = st;
          return true;
        }
      }
    }
  }

  return false;
}

bool UPnP::ForwardPort(uint16_t &inoutPort, const std::string &localIp,
                       std::string &outPublicIp) {
  std::string host, ctrlUrl, serviceType;
  uint16_t routerPort = 0;

  if (!DiscoverRouterAndService(host, routerPort, ctrlUrl, serviceType)) {
    return false;
  }

  g_controlHost = host;
  g_controlPort = routerPort;
  g_controlUrl = ctrlUrl;
  g_serviceType = serviceType;

  // 1. Modemin Dis (WAN) IP'sini Al
  std::string getIpAction = g_serviceType + "#GetExternalIPAddress";
  std::ostringstream getIpBody;
  getIpBody << "<?xml version=\"1.0\"?>\r\n"
            << "<s:Envelope "
               "xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
               "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/"
               "\">\r\n"
            << "<s:Body>\r\n"
            << "<u:GetExternalIPAddress xmlns:u=\"" << g_serviceType
            << "\">\r\n"
            << "</u:GetExternalIPAddress>\r\n"
            << "</s:Body>\r\n"
            << "</s:Envelope>\r\n";

  std::string ipRes = HttpPost(g_controlHost, g_controlPort, g_controlUrl,
                               getIpAction, getIpBody.str());

  std::string parsedIp;
  if (ParseXmlTag(ipRes, "NewExternalIPAddress", parsedIp) &&
      !parsedIp.empty() && parsedIp != "0.0.0.0") {
    outPublicIp = parsedIp;
  }

  // 2. Modeme Port Acma SOAP Emri Gonder (Cakisma olursa sonraki portlari dene)
  std::string soapAction = g_serviceType + "#AddPortMapping";
  uint16_t targetPort = inoutPort;

  for (int attempt = 0; attempt < 10; attempt++) {
    // Onceki cakismayi temizlemeyi dene
    RemovePort(targetPort);

    std::ostringstream body;
    body << "<?xml version=\"1.0\"?>\r\n"
         << "<s:Envelope "
            "xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
            "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">\r\n"
         << "<s:Body>\r\n"
         << "<u:AddPortMapping xmlns:u=\"" << g_serviceType << "\">\r\n"
         << "  <NewRemoteHost></NewRemoteHost>\r\n"
         << "  <NewExternalPort>" << targetPort << "</NewExternalPort>\r\n"
         << "  <NewProtocol>UDP</NewProtocol>\r\n"
         << "  <NewInternalPort>" << targetPort << "</NewInternalPort>\r\n"
         << "  <NewInternalClient>" << localIp << "</NewInternalClient>\r\n"
         << "  <NewEnabled>1</NewEnabled>\r\n"
         << "  <NewPortMappingDescription>cppshare</"
            "NewPortMappingDescription>\r\n"
         << "  <NewLeaseDuration>0</NewLeaseDuration>\r\n"
         << "</u:AddPortMapping>\r\n"
         << "</s:Body>\r\n"
         << "</s:Envelope>\r\n";

    std::string res = HttpPost(g_controlHost, g_controlPort, g_controlUrl,
                               soapAction, body.str());

    if (res.find("AddPortMappingResponse") != std::string::npos ||
        (res.find("200 OK") != std::string::npos &&
         res.find("Fault") == std::string::npos)) {
      inoutPort = targetPort;
      return !outPublicIp.empty();
    }

    // Cakisma veya hata varsa bir sonraki portu dene
    targetPort++;
  }

  return false;
}

void UPnP::RemovePort(uint16_t port) {
  if (g_controlHost.empty() || g_controlUrl.empty() || g_serviceType.empty())
    return;

  std::string soapAction = g_serviceType + "#DeletePortMapping";
  std::ostringstream body;
  body << "<?xml version=\"1.0\"?>\r\n"
       << "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
          "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">\r\n"
       << "<s:Body>\r\n"
       << "<u:DeletePortMapping xmlns:u=\"" << g_serviceType << "\">\r\n"
       << "  <NewRemoteHost></NewRemoteHost>\r\n"
       << "  <NewExternalPort>" << port << "</NewExternalPort>\r\n"
       << "  <NewProtocol>UDP</NewProtocol>\r\n"
       << "</u:DeletePortMapping>\r\n"
       << "</s:Body>\r\n"
       << "</s:Envelope>\r\n";

  HttpPost(g_controlHost, g_controlPort, g_controlUrl, soapAction, body.str());
}
