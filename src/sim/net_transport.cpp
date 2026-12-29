#include "sim/net_transport.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

// The Windows half of this file has never been run.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // or std::min and std::max below are windows.h's macros
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t kInvalidSocket = -1;
#endif

namespace osc::sim {

namespace {

/// How far a peer may fall behind in reading. LockstepSession gives up on one
/// that is 30 frames behind; this is 30 of the longest messages.
constexpr size_t kMaxQueuedBytes = 30 * kMaxMessageBytes;

void net_startup() {
#ifdef _WIN32
    static bool started = false;
    if (!started) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        started = true; // process-lifetime; matched by no explicit cleanup
    }
#endif
}

void close_socket(socket_t s) {
    if (s == kInvalidSocket) return;
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
}

/// Did the last send or recv fail only because it would have had to wait?
bool would_block() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

void set_peer_options(socket_t s) {
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
#else
    ::fcntl(s, F_SETFL, ::fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one),
               sizeof(one));
#ifdef SO_NOSIGPIPE
    // Writing to a peer that has gone is an error to handle, not a signal
    // that ends the process. Linux says so per send() instead, below.
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

/// Is there something to read, or a closed connection to notice, right now?
/// Not select(): its fd_set has room for FD_SETSIZE descriptors, and anyone
/// who can reach the port can use up the numbers below that.
bool readable(socket_t s) {
#ifdef _WIN32
    WSAPOLLFD entry{s, POLLRDNORM, 0};
    return WSAPoll(&entry, 1, 0) > 0;
#else
    pollfd entry{s, POLLIN, 0};
    return ::poll(&entry, 1, 0) > 0;
#endif
}

/// Bytes the system already holds for this socket.
size_t waiting_bytes(socket_t s) {
#ifdef _WIN32
    u_long n = 0;
    return ioctlsocket(s, FIONREAD, &n) == 0 ? n : 0;
#else
    int n = 0;
    return ::ioctl(s, FIONREAD, &n) == 0 && n > 0 ? static_cast<size_t>(n) : 0;
#endif
}

std::string peer_name(socket_t s) {
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    char text[INET_ADDRSTRLEN] = "?";
    if (getpeername(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0)
        inet_ntop(AF_INET, &addr.sin_addr, text, sizeof(text));
    return std::string(text) + ":" + std::to_string(ntohs(addr.sin_port));
}

void frame_message(std::vector<u8>& out, const std::vector<u8>& msg) {
    u32 len = static_cast<u32>(msg.size());
    out.push_back(static_cast<u8>(len & 0xFF));
    out.push_back(static_cast<u8>((len >> 8) & 0xFF));
    out.push_back(static_cast<u8>((len >> 16) & 0xFF));
    out.push_back(static_cast<u8>((len >> 24) & 0xFF));
    out.insert(out.end(), msg.begin(), msg.end());
}

} // namespace

struct TcpTransport::Impl {
    bool is_host = false;
    socket_t listen_fd = kInvalidSocket;
    u16 bound_port = 0;
    bool ok = false;

    struct Conn {
        socket_t fd = kInvalidSocket;
        std::vector<u8> rbuf; // accumulates until whole frames are available
        std::vector<u8> sbuf; // sent, but not yet taken by the system
        std::string peer;     // address, for the log
    };
    std::vector<Conn> conns;

    ~Impl() {
        for (auto& c : conns) close_socket(c.fd);
        close_socket(listen_fd);
    }

    static void close_conn(Conn& c) {
        close_socket(c.fd);
        c.fd = kInvalidSocket;
    }

    /// Hand the system as much of the queue as it takes. As in retail
    /// (CNetTCPConnection::Push, SupremeCommander.exe 0x0048b261) nothing
    /// waits for a peer that does not read. Unlike retail, the queue has an
    /// end.
    static void flush(Conn& c) {
        size_t sent = 0;
        while (c.fd != kInvalidSocket && sent < c.sbuf.size()) {
            const int n = static_cast<int>(
                send(c.fd, reinterpret_cast<const char*>(c.sbuf.data() + sent),
                     static_cast<int>(c.sbuf.size() - sent), kSendFlags));
            if (n > 0) {
                sent += static_cast<size_t>(n);
            } else if (would_block()) {
                break;
            } else {
                spdlog::warn("[net] connection to {} lost while sending", c.peer);
                close_conn(c);
            }
        }
        c.sbuf.erase(c.sbuf.begin(), c.sbuf.begin() + static_cast<long>(sent));
        if (c.fd != kInvalidSocket && c.sbuf.size() > kMaxQueuedBytes) {
            spdlog::warn("[net] {} has stopped reading ({} bytes behind); "
                         "connection closed", c.peer, c.sbuf.size());
            close_conn(c);
        }
    }

    static void send_to(Conn& c, const std::vector<u8>& framed) {
        if (c.fd == kInvalidSocket) return;
        c.sbuf.insert(c.sbuf.end(), framed.begin(), framed.end());
        flush(c);
    }

    /// Pull all complete frames out of a connection buffer. False when the
    /// next one is longer than a message can be: waiting for it would let the
    /// peer fill our memory.
    static bool extract_frames(std::vector<u8>& buf,
                               std::vector<std::vector<u8>>& out) {
        bool ok = true;
        size_t off = 0;
        while (buf.size() - off >= 4) {
            u32 len = static_cast<u32>(buf[off]) |
                      (static_cast<u32>(buf[off + 1]) << 8) |
                      (static_cast<u32>(buf[off + 2]) << 16) |
                      (static_cast<u32>(buf[off + 3]) << 24);
            if (len > kMaxMessageBytes) {
                ok = false;
                break;
            }
            if (buf.size() - off - 4 < len) break; // frame incomplete
            out.emplace_back(buf.begin() + static_cast<long>(off + 4),
                             buf.begin() + static_cast<long>(off + 4 + len));
            off += 4 + len;
        }
        if (off > 0) buf.erase(buf.begin(), buf.begin() + static_cast<long>(off));
        return ok;
    }
};

TcpTransport::TcpTransport(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
TcpTransport::~TcpTransport() = default;

std::unique_ptr<TcpTransport> TcpTransport::host(u16 port) {
    net_startup();
    auto impl = std::make_unique<Impl>();
    impl->is_host = true;
    socket_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == kInvalidSocket) return std::unique_ptr<TcpTransport>(new TcpTransport(std::move(impl)));
    int one = 1;
    // Take the port over from a game that has just ended, but not from one that
    // is running: on Windows SO_REUSEADDR would allow that as well.
#ifdef _WIN32
    constexpr int kOwnPort = SO_EXCLUSIVEADDRUSE;
#else
    constexpr int kOwnPort = SO_REUSEADDR;
#endif
    setsockopt(s, SOL_SOCKET, kOwnPort, reinterpret_cast<const char*>(&one),
               sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(s, 8) != 0) {
        close_socket(s);
        return std::unique_ptr<TcpTransport>(new TcpTransport(std::move(impl)));
    }
    socklen_t alen = sizeof(addr);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &alen) == 0)
        impl->bound_port = ntohs(addr.sin_port);
    impl->listen_fd = s;
    impl->ok = true;
    return std::unique_ptr<TcpTransport>(new TcpTransport(std::move(impl)));
}

std::unique_ptr<TcpTransport> TcpTransport::join(const std::string& address,
                                                 u16 port) {
    net_startup();
    auto impl = std::make_unique<Impl>();
    impl->is_host = false;
    socket_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == kInvalidSocket) return std::unique_ptr<TcpTransport>(new TcpTransport(std::move(impl)));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, address.c_str(), &addr.sin_addr) != 1 ||
        connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_socket(s);
        return std::unique_ptr<TcpTransport>(new TcpTransport(std::move(impl)));
    }
    set_peer_options(s);
    impl->conns.push_back({s, {}, {}, peer_name(s)});
    impl->bound_port = port;
    impl->ok = true;
    return std::unique_ptr<TcpTransport>(new TcpTransport(std::move(impl)));
}

int TcpTransport::poll_connections() {
    if (!impl_->is_host || impl_->listen_fd == kInvalidSocket)
        return peer_count();
    while (readable(impl_->listen_fd)) {
        socket_t c = accept(impl_->listen_fd, nullptr, nullptr);
        if (c == kInvalidSocket) break;
        set_peer_options(c);
        impl_->conns.push_back({c, {}, {}, peer_name(c)});
    }
    return peer_count();
}

void TcpTransport::broadcast(const std::vector<u8>& msg) {
    if (msg.size() > kMaxMessageBytes) {
        spdlog::error("[net] message of {} bytes not sent: the limit is {}",
                      msg.size(), kMaxMessageBytes);
        return;
    }
    std::vector<u8> framed;
    frame_message(framed, msg);
    for (auto& c : impl_->conns) Impl::send_to(c, framed);
}

std::vector<std::vector<u8>> TcpTransport::receive() {
    std::vector<std::vector<u8>> out;
    if (impl_->is_host) poll_connections();

    for (auto& c : impl_->conns) {
        Impl::flush(c);
        if (!readable(c.fd)) continue;
        // Read what had arrived when this call began and leave the rest for
        // the next one, so that a peer which never stops sending can neither
        // hold the frame loop here nor grow the buffer without end.
        size_t left = std::max<size_t>(waiting_bytes(c.fd), 1);
        while (left > 0) {
            u8 tmp[4096];
            const int n = static_cast<int>(
                recv(c.fd, reinterpret_cast<char*>(tmp),
                     static_cast<int>(std::min(left, sizeof(tmp))), 0));
            if (n < 0 && would_block()) break;
            if (n <= 0) { // peer closed or errored
                Impl::close_conn(c);
                break;
            }
            c.rbuf.insert(c.rbuf.end(), tmp, tmp + n);
            left -= static_cast<size_t>(n);
        }
    }

    for (auto& c : impl_->conns) {
        std::vector<std::vector<u8>> frames;
        if (!Impl::extract_frames(c.rbuf, frames)) {
            spdlog::warn("[net] {} announced a message over {} bytes; "
                         "connection closed", c.peer, kMaxMessageBytes);
            Impl::close_conn(c);
        }
        for (auto& f : frames) {
            if (impl_->is_host) {
                std::vector<u8> framed;
                frame_message(framed, f);
                for (auto& other : impl_->conns)
                    if (&other != &c) Impl::send_to(other, framed);
            }
            out.push_back(std::move(f));
        }
    }
    std::erase_if(impl_->conns,
                  [](const Impl::Conn& c) { return c.fd == kInvalidSocket; });
    return out;
}

int TcpTransport::peer_count() const {
    int n = 0;
    for (const auto& c : impl_->conns)
        if (c.fd != kInvalidSocket) ++n;
    return n;
}

u16 TcpTransport::port() const { return impl_->bound_port; }
bool TcpTransport::ok() const { return impl_->ok; }

} // namespace osc::sim
