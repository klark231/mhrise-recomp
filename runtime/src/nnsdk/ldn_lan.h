#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace nnsdk::ldn_lan {

inline constexpr uint16_t kPort = 11452;

struct Address {
    uint32_t ip = 0, mask = 0;  // Host byte order.

    uint32_t broadcast() const { return ip | ~mask; }
    bool peer(uint32_t other) const {
        return ip && other != ip && other != broadcast() && other != (ip & mask) &&
               (other & mask) == (ip & mask);
    }
};

bool enabled();
bool diagnostics_enabled();
Address interface_address();

void record(const char* source, const char* format, ...) __attribute__((format(printf, 2, 3)));
void game_io(bool sending, size_t bytes);
void report_game_io();
void socket_error(const char* operation, int fd, int error);

enum class Type : uint8_t { Scan, ScanResponse, Connect, SyncNetwork };

using Packet = std::array<uint8_t, 12 + 0x480>;

std::vector<uint8_t> encode(Type type, const uint8_t* body = nullptr, size_t size = 0);
bool decode(const Packet& packet, size_t size, Type& type, std::vector<uint8_t>& body);

// A TCP read may stop anywhere in the header or body. Only consume bytes for this frame.
class StreamReader {
public:
    enum class Status { Pending, Complete, EndOfStream, InvalidFrame, SocketError };
    Status read(int fd, Type& type, std::vector<uint8_t>& body);

private:
    Packet packet_{};
    size_t used_ = 0;
};

}  // namespace nnsdk::ldn_lan
