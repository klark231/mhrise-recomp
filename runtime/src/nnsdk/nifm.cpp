// nn::nifm: no internet for the game, as in airplane mode, except for Local Play. Initialize works, a network request is
// settled at once as refused (never left "on hold", which the game polls) and there's no IP or proxy. With
// SetLocalNetworkMode(true) (Local Play, ldn.cpp, which reaches other players through hub servers or directly) the
// request is accepted: IsNetworkAvailable says yes and the game goes on to nn::ldn.

#include <arpa/inet.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "nnsdk/ldn_lan.h"
#include "nnsdk/types.h"

struct in_addr;

namespace nn::socket {
struct InAddr;
}

namespace nn::nifm {

struct ProxySetting;

namespace {

// nifm (110) 300: "no hay conexión a Internet", lo que contesta el servicio a quien pide la IP o el proxy sin red.
constexpr Result kResultNoInternetConnection{110 | (300 << 9)};

}  // namespace

Result Initialize() { return ResultSuccess; }

std::atomic<bool> g_local{false};      // SetLocalNetworkMode(true): a Local Play request
std::atomic<bool> g_accepted{false};   // the current request was accepted

void SubmitNetworkRequest() {
    g_accepted = g_local.load();
    static std::atomic<int> logged{0};
    if (logged++ < 4) printf("[nifm] network request: %s\n", g_accepted ? "accepted (Local Play)" : "refused (no connection)");
}
void CancelNetworkRequest() { g_accepted = false; }
void SetLocalNetworkMode(bool local) { g_local = local; }
bool IsNetworkRequestOnHold() { return false; }
bool IsNetworkAvailable() { return g_accepted.load(); }
// En la consola enseña el applet de error de red; aquí no hay nada que el usuario pueda arreglar: false.
bool HandleNetworkRequestErrorResult() { return false; }

Result GetCurrentIpConfigInfo(in_addr* ip, in_addr* mask, in_addr* gateway, in_addr* dns1, in_addr* dns2) {
    if (!nnsdk::ldn_lan::enabled()) return kResultNoInternetConnection;
    const auto local = nnsdk::ldn_lan::interface_address();
    if (!local.ip) return kResultNoInternetConnection;
    if (ip) ip->s_addr = htonl(local.ip);
    if (mask) mask->s_addr = htonl(local.mask);
    if (gateway) gateway->s_addr = 0;
    if (dns1) dns1->s_addr = 0;
    if (dns2) dns2->s_addr = 0;
    return ResultSuccess;
}

Result GetCurrentPrimaryIpAddress(in_addr* ip) {
    return GetCurrentIpConfigInfo(ip, nullptr, nullptr, nullptr, nullptr);
}

Result GetCurrentPrimaryIpAddress(socket::InAddr* ip) {
    in_addr address{};
    const auto result = GetCurrentPrimaryIpAddress(&address);
    if (result.value == 0 && ip) memcpy(ip, &address.s_addr, sizeof address.s_addr);
    return result;
}
Result GetCurrentProxySetting(ProxySetting*) { return kResultNoInternetConnection; }

}  // namespace nn::nifm
