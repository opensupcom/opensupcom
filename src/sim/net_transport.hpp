#pragma once

#include "core/types.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace osc::sim {

/// Retail's messages have a u16 length that counts their three-byte header (exe 0x0047bd40), so
/// it never sent or took a longer one. Both ends check it, because the length that arrives is
/// the peer's word.
inline constexpr size_t kMaxMessageBytes = 0xFFFF;

/// Messages to and from all other peers.
class INetTransport {
public:
    virtual ~INetTransport() = default;
    /// Send a message to every other peer.
    virtual void broadcast(const std::vector<u8>& msg) = 0;
    virtual std::vector<std::vector<u8>> receive() = 0;
};

/// Connects several LoopbackTransports in one process.
class LoopbackHub {
public:
    int add_endpoint() {
        inboxes_.emplace_back();
        return static_cast<int>(inboxes_.size()) - 1;
    }
    void broadcast(int from, const std::vector<u8>& msg) {
        for (int i = 0; i < static_cast<int>(inboxes_.size()); ++i)
            if (i != from) inboxes_[i].push_back(msg);
    }
    std::vector<std::vector<u8>> drain(int id) {
        std::vector<std::vector<u8>> out;
        if (id >= 0 && id < static_cast<int>(inboxes_.size()))
            std::swap(out, inboxes_[static_cast<size_t>(id)]);
        return out;
    }

private:
    std::vector<std::vector<std::vector<u8>>> inboxes_;
};

class LoopbackTransport : public INetTransport {
public:
    LoopbackTransport(LoopbackHub& hub, int id) : hub_(&hub), id_(id) {}
    void broadcast(const std::vector<u8>& msg) override { hub_->broadcast(id_, msg); }
    std::vector<std::vector<u8>> receive() override { return hub_->drain(id_); }

private:
    LoopbackHub* hub_;
    int id_;
};

/// The host passes each message on to the others. Nothing waits for a peer, and one that stops
/// reading is disconnected.
class TcpTransport : public INetTransport {
public:
    static std::unique_ptr<TcpTransport> host(u16 port);
    static std::unique_ptr<TcpTransport> join(const std::string& address, u16 port);

    ~TcpTransport() override;
    TcpTransport(const TcpTransport&) = delete;
    TcpTransport& operator=(const TcpTransport&) = delete;

    void broadcast(const std::vector<u8>& msg) override;
    std::vector<std::vector<u8>> receive() override;

    /// Host: takes in waiting peers and returns how many are connected.
    int poll_connections();
    int peer_count() const;
    u16 port() const;   // actual bound port (useful when host(0))
    bool ok() const;    // false if the socket setup failed

private:
    struct Impl;
    explicit TcpTransport(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace osc::sim
