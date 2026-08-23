#ifndef CPPSHARE_UPNP_HPP
#define CPPSHARE_UPNP_HPP

#include <cstdint>
#include <string>

namespace UPnP {
// Modeme otomatik olarak UPnP üzerinden UDP port yönlendirmesi yaptırır
// ve modemin gerçek Dış (WAN) IP adresini döner
bool ForwardPort(uint16_t port, const std::string &localIp,
                 std::string &outPublicIp);

// Oturum bittiğinde port yönlendirmesini temizler
void RemovePort(uint16_t port);
} // namespace UPnP

#endif // !CPPSHARE_UPNP_HPP
