#ifndef CPPSHARE_UPNP_HPP
#define CPPSHARE_UPNP_HPP

#include <cstdint>
#include <string>

namespace UPnP {
// Modeme dinamik UPnP XML kesfi (WANIPConnection veya WANPPPConnection)
// uzerinden otomatik UDP port yonlendirmesi yaptirir ve WAN IP adresini alir.
// Port cakismasi olursa inoutPort guncellenir.
bool ForwardPort(uint16_t &inoutPort, const std::string &localIp,
                 std::string &outPublicIp);

// Oturum bittiginde port yonlendirmesini temizler
void RemovePort(uint16_t port);
} // namespace UPnP

#endif // !CPPSHARE_UPNP_HPP
