#include "nnsdk/ldn_lan.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

#ifdef __ANDROID__
#include <jni.h>
#endif

#include "nnsdk/ini.h"

namespace nnsdk::ldn_lan {

bool enabled() {
    static const bool value = ini::on("ldn_mitm");
    return value;
}

bool diagnostics_enabled() {
    static const bool value = enabled() && ini::on("ldn_diagnostics");
    return value;
}

Address interface_address() {
    ifaddrs* interfaces = nullptr;
    if (getifaddrs(&interfaces) != 0) return {};
    Address selected;
    for (const ifaddrs* it = interfaces; it; it = it->ifa_next) {
        if (!it->ifa_addr || !it->ifa_netmask || it->ifa_addr->sa_family != AF_INET ||
            (it->ifa_flags & (IFF_UP | IFF_BROADCAST | IFF_LOOPBACK)) != (IFF_UP | IFF_BROADCAST))
            continue;
        const bool wifi = strncmp(it->ifa_name, "wlan", 4) == 0;
        if (selected.ip && !wifi) continue;
        const Address candidate{
            ntohl(reinterpret_cast<const sockaddr_in*>(it->ifa_addr)->sin_addr.s_addr),
            ntohl(reinterpret_cast<const sockaddr_in*>(it->ifa_netmask)->sin_addr.s_addr)};
        if (!candidate.ip || !candidate.mask) continue;
        selected = candidate;
        if (wifi) break;
    }
    freeifaddrs(interfaces);
    return selected;
}

namespace {

void append_event(const char* directory, const char* source, const char* message) {
    if (!directory || !*directory) return;
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    const std::string path = std::string(directory) + "/lan-diagnostics.log";
    constexpr off_t kLogLimit = 512 * 1024;
    struct stat s{};
    if (stat(path.c_str(), &s) == 0 && s.st_size >= kLogLimit &&
        rename(path.c_str(), (path + ".1").c_str()) != 0) return;
    FILE* file = fopen(path.c_str(), "ae");
    if (!file) return;
    timespec now{}, monotonic{};
    clock_gettime(CLOCK_REALTIME, &now);
    clock_gettime(CLOCK_MONOTONIC, &monotonic);
    tm date{};
    gmtime_r(&now.tv_sec, &date);
    char timestamp[32]{};
    strftime(timestamp, sizeof timestamp, "%Y-%m-%dT%H:%M:%S", &date);
    fprintf(file, "%s.%03ldZ mono_ms=%lld pid=%d [%s] %s\n", timestamp, now.tv_nsec / 1000000L,
            static_cast<long long>(monotonic.tv_sec) * 1000 + monotonic.tv_nsec / 1000000, getpid(), source, message);
    fclose(file);
}

struct Traffic {
    std::atomic<uint64_t> sent{0}, received{0}, sent_bytes{0}, received_bytes{0};
};
Traffic traffic;

// ldn_mitm LANPacketHeader, little endian. A zero in a compressed body is followed by the count
// of additional zero bytes. Peers also accept an uncompressed body.
constexpr uint8_t kMagic[] = {0x00, 0x14, 0x45, 0x11};
constexpr size_t kHeaderSize = 12;
constexpr size_t kBodySizes[] = {0, 0x480, 0x40, 0x480};

size_t load_size(const uint8_t* bytes) { return bytes[0] | size_t{bytes[1]} << 8; }

size_t frame_size(const Packet& packet) {
    if (memcmp(packet.data(), kMagic, sizeof kMagic) != 0 ||
        packet[4] >= std::size(kBodySizes) || packet[5] > 1)
        return 0;
    const size_t expected = kBodySizes[packet[4]];
    const size_t wire_size = load_size(packet.data() + 6);
    const bool valid_size = packet[5] ? wire_size <= expected && load_size(packet.data() + 8) == expected
                                      : wire_size == expected;
    return valid_size ? kHeaderSize + wire_size : 0;
}

}  // namespace

void record(const char* source, const char* format, ...) {
    if (!diagnostics_enabled()) return;
    const int saved_errno = errno;
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof message, format, args);
    va_end(args);
    append_event(getenv("NIER_DATA"), source, message);
    errno = saved_errno;
}

void game_io(bool sending, size_t bytes) {
    if (!diagnostics_enabled()) return;
    (sending ? traffic.sent : traffic.received).fetch_add(1, std::memory_order_relaxed);
    (sending ? traffic.sent_bytes : traffic.received_bytes).fetch_add(bytes, std::memory_order_relaxed);
}

void report_game_io() {
    if (!diagnostics_enabled()) return;
    const auto sent = traffic.sent.exchange(0, std::memory_order_relaxed);
    const auto received = traffic.received.exchange(0, std::memory_order_relaxed);
    const auto sent_bytes = traffic.sent_bytes.exchange(0, std::memory_order_relaxed);
    const auto received_bytes = traffic.received_bytes.exchange(0, std::memory_order_relaxed);
    record("traffic", "tx_ops=%llu rx_ops=%llu tx_bytes=%llu rx_bytes=%llu",
           static_cast<unsigned long long>(sent), static_cast<unsigned long long>(received),
           static_cast<unsigned long long>(sent_bytes), static_cast<unsigned long long>(received_bytes));
}

void socket_error(const char* operation, int fd, int error) {
    if (!diagnostics_enabled()) return;
    // Polling nonblocking sockets without data is normal.
    if (error == EAGAIN || error == EWOULDBLOCK || error == EINTR || error == EINPROGRESS ||
        error == EALREADY || error == ENOTSOCK) return;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    static std::atomic<time_t> last[256]{};
    auto& slot = last[static_cast<unsigned>(error) % std::size(last)];
    time_t previous = slot.load(std::memory_order_relaxed);
    if ((previous == 0 || now.tv_sec - previous >= 5) &&
        slot.compare_exchange_strong(previous, now.tv_sec, std::memory_order_relaxed))
        record("socket", "%s fd=%d errno=%d (%s)", operation, fd, error, strerror(error));
    errno = error;
}

#ifdef __ANDROID__
extern "C" JNIEXPORT void JNICALL Java_io_github_iamwilmar_mhriseport_LanDiagnostics_nativeRecord(
    JNIEnv* env, jclass, jstring directory, jstring event) {
    const char* path = env->GetStringUTFChars(directory, nullptr);
    if (!path) return;
    if (const char* message = env->GetStringUTFChars(event, nullptr)) {
        append_event(path, "android", message);
        env->ReleaseStringUTFChars(event, message);
    }
    env->ReleaseStringUTFChars(directory, path);
}
#endif

std::vector<uint8_t> encode(Type type, const uint8_t* body, size_t size) {
    std::vector<uint8_t> frame(kHeaderSize + size, 0);
    memcpy(frame.data(), kMagic, sizeof kMagic);
    frame[4] = static_cast<uint8_t>(type);
    frame[6] = static_cast<uint8_t>(size);
    frame[7] = static_cast<uint8_t>(size >> 8);
    if (size) memcpy(frame.data() + kHeaderSize, body, size);
    return frame;
}

bool decode(const Packet& packet, size_t size, Type& type, std::vector<uint8_t>& body) {
    if (size < kHeaderSize || size != frame_size(packet)) return false;
    type = static_cast<Type>(packet[4]);
    const size_t expected = kBodySizes[packet[4]];
    if (!packet[5]) {
        body.assign(packet.begin() + kHeaderSize, packet.begin() + size);
        return true;
    }
    body.clear();
    for (size_t pos = kHeaderSize; pos < size;) {
        const uint8_t value = packet[pos++];
        if (body.size() == expected) return false;
        body.push_back(value);
        if (value) continue;
        if (pos == size || packet[pos] > expected - body.size()) return false;
        body.insert(body.end(), packet[pos++], 0);
    }
    return body.size() == expected;
}

StreamReader::Status StreamReader::read(int fd, Type& type, std::vector<uint8_t>& body) {
    for (;;) {
        const size_t need = used_ < kHeaderSize ? kHeaderSize : frame_size(packet_);
        if (!need) return Status::InvalidFrame;
        if (used_ == need) {
            used_ = 0;
            return decode(packet_, need, type, body) ? Status::Complete : Status::InvalidFrame;
        }
        const ssize_t received = recv(fd, packet_.data() + used_, need - used_, MSG_DONTWAIT);
        if (received > 0) {
            used_ += static_cast<size_t>(received);
        } else if (received == 0) {
            return Status::EndOfStream;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return Status::Pending;
        } else if (errno != EINTR) {
            return Status::SocketError;
        }
    }
}

}  // namespace nnsdk::ldn_lan
