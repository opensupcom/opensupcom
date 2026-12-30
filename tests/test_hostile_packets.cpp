// Replay files and network messages from other computers. Anybody on the network can open a
// connection to a LAN host and write what they like.

#include "alloc_probe.hpp"
#include "hostile_bytes.hpp"

#include "sim/army_brain.hpp"
#include "sim/command_codec.hpp"
#include "sim/lockstep_session.hpp"
#include "sim/manipulator.hpp"
#include "sim/net_transport.hpp"
#include "sim/replay.hpp"
#include "sim/shield.hpp"
#include "sim/sim_state.hpp"
#include "sim/unit.hpp"

#include <catch2/catch_test_macros.hpp>

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace osc;
using namespace osc::sim;
using osc::test::AllocProbe;
using osc::test::LogLines;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

ScheduledCommand move_order(u32 tick, std::vector<u32> units) {
    ScheduledCommand c;
    c.exec_tick = tick;
    c.command.type = CommandType::Move;
    c.command.target_pos = {500.0f, 0.0f, 20.0f};
    c.command.blueprint_id = "uel0001";
    c.unit_ids = std::move(units);
    return c;
}

/// One order for three units. Its last 16 bytes are the unit count and ids,
/// and the 20 before those the two texts and the heading.
Replay small_replay() {
    Replay replay;
    replay.victory_condition = "domination";
    replay.commands.push_back(move_order(3, {7, 8, 9}));
    return replay;
}

template <typename T>
void poke(std::vector<u8>& bytes, size_t at, T value) {
    REQUIRE(at + sizeof(value) <= bytes.size());
    std::memcpy(bytes.data() + at, &value, sizeof(value));
}

} // namespace

// --- Replays ----------------------------------------------------------------

TEST_CASE("Replay: every cut-off copy is refused without a large request",
          "[hostile][replay]") {
    const auto whole = small_replay().serialize();
    Replay out;
    REQUIRE(Replay::deserialize(whole, out));
    CHECK(out.commands.size() == 1);
    for (size_t length = 0; length < whole.size(); length++) {
        CAPTURE(length);
        const std::vector<u8> cut(whole.begin(), whole.begin() + static_cast<long>(length));
        AllocProbe probe;
        CHECK_FALSE(Replay::deserialize(cut, out));
        CHECK(probe.largest() < 65536);
        CHECK(out.commands.empty());
    }
}

TEST_CASE("Replay: counts and values that cannot be true are refused",
          "[hostile][replay]") {
    auto bytes = small_replay().serialize();
    const size_t count_at = 4 + 4 + 4 + 4 + 4 + std::strlen("domination");
    const size_t command_at = count_at + 4;
    std::string reason = "command 1 of 1 is damaged";
    SECTION("command count") {
        poke<u32>(bytes, count_at, 0xFFFFFFFF);
        reason = "4294967295 commands do not fit";
    }
    SECTION("unit count") { poke<u32>(bytes, bytes.size() - 16, 0xFFFFFFFF); }
    SECTION("one unit more than there are") { poke<u32>(bytes, bytes.size() - 16, 4); }
    SECTION("text length") { poke<u32>(bytes, bytes.size() - 16 - 8, 0xFFFFFFFF); }
    SECTION("command type 0") { poke<u8>(bytes, command_at + 9, 0); }
    SECTION("command type between two others") { poke<u8>(bytes, command_at + 9, 3); }
    SECTION("command type 255") { poke<u8>(bytes, command_at + 9, 255); }
    SECTION("position") {
        poke<f32>(bytes, command_at + 10, std::numeric_limits<f32>::quiet_NaN());
    }
    LogLines log;
    AllocProbe probe;
    Replay out;
    CHECK_FALSE(Replay::deserialize(bytes, out, "game.oscreplay"));
    CHECK(probe.largest() < 65536);
    CHECK(out.commands.empty());
    CHECK(log.all().size() == 1);
    CHECK(log.naming("game.oscreplay", reason) == 1);
}

// --- Lockstep messages ------------------------------------------------------

namespace {

/// Two peers over the in-process hub. Messages from A pass through `wire`.
struct Peers {
    LuaGuard ga, gb;
    SimState a{ga.L, nullptr}, b{gb.L, nullptr};
    LoopbackHub hub;
    LoopbackTransport ta{hub, hub.add_endpoint()}, tb{hub, hub.add_endpoint()};
    int spy = hub.add_endpoint();
    LockstepSession sa{a, ta, 0, {0, 1}}, sb{b, tb, 1, {0, 1}};
    u32 unit = 0;

    Peers() {
        for (auto* sim : {&a, &b}) {
            sim->add_army("ARMY_1", "ARMY_1");
            auto u = std::make_unique<Unit>();
            u->set_army(0);
            u->set_max_speed(5.0f);
            u->set_motion_type("RULEUMT_Land");
            unit = sim->entity_registry().register_entity(std::move(u));
        }
    }
    f32 x_in(SimState& sim) const {
        return static_cast<Unit*>(sim.entity_registry().find(unit))->position().x;
    }
};

} // namespace

TEST_CASE("Lockstep: a damaged frame is ignored, whatever it claims",
          "[hostile][lockstep]") {
    Peers p;
    p.sa.submit_local({p.unit}, move_order(1, {}).command, true);
    p.sa.send_frame();
    const auto good = p.hub.drain(p.spy).at(0);
    p.hub.drain(1); // B gets the damaged copies instead
    const size_t count_at = 4 + 4 + 4 + 1 + 4 + 4;
    const size_t units_at = good.size() - 8;

    std::vector<std::vector<u8>> bad(6, good);
    poke<u32>(bad[0], count_at, 0xFFFFFFFF);
    poke<u32>(bad[1], units_at, 0xFFFFFFFF);
    poke<u8>(bad[2], count_at + 4 + 9, 200);
    bad[3].resize(good.size() - 1);
    poke<u32>(bad[4], count_at + 4 + 4, 1); // an order in B's name
    poke<u32>(bad[5], 4, 1);                // all of it in B's name

    LogLines log;
    p.sb.send_frame();
    for (const auto& message : bad) {
        p.ta.broadcast(message);
        AllocProbe probe;
        p.sb.receive_and_advance();
        CHECK(probe.largest() < 65536);
        CHECK(p.b.tick_count() == 0); // the frame did not count as confirmed
    }
    CHECK(log.naming("[lockstep] malformed frame 1 from source 0") == 1);

    p.ta.broadcast(good);
    p.sb.receive_and_advance();
    CHECK(p.b.tick_count() == 1);
}

TEST_CASE("Lockstep: orders too long for one message go in several",
          "[hostile][lockstep]") {
    Peers p;
    // 40 orders for 2000 units each: 320 KB, where a message holds 64.
    std::vector<u32> units(2000, p.unit);
    for (u32 i = 0; i < 40; i++) {
        auto order = move_order(1, {}).command;
        order.target_pos.x = 100.0f + static_cast<f32>(i);
        p.sa.submit_local(units, order, i == 0);
    }
    p.sa.send_frame();
    p.sb.send_frame();

    const auto messages = p.hub.drain(p.spy); // A's, then B's one
    REQUIRE(messages.size() > 2);
    for (const auto& m : messages) CHECK(m.size() < kMaxMessageBytes);

    // Until the last part arrives, B must not run the tick they belong to.
    p.hub.drain(1);
    for (size_t i = 0; i + 2 < messages.size(); i++) {
        p.ta.broadcast(messages[i]);
        p.sb.receive_and_advance();
        CHECK(p.b.tick_count() == 0);
    }
    p.ta.broadcast(messages[messages.size() - 2]);
    p.sb.receive_and_advance();
    p.sa.receive_and_advance();
    CHECK(p.b.tick_count() == 1);
    CHECK(p.a.tick_count() == 1);
    CHECK(p.a.compute_sync_checksum() == p.b.compute_sync_checksum());
    CHECK(p.x_in(p.b) > 0.0f);
}

TEST_CASE("Lockstep: an order the peers would refuse is not carried out here",
          "[hostile][lockstep]") {
    Peers p;
    auto order = move_order(1, {}).command;
    LogLines log;
    SECTION("too many units for a message") {
        p.sa.submit_local(std::vector<u32>(20000, p.unit), order, true);
    }
    SECTION("a position that is not a number") {
        order.target_pos.x = std::numeric_limits<f32>::quiet_NaN();
        p.sa.submit_local({p.unit}, order, true);
    }
    CHECK(log.naming("[lockstep] order type 2", "dropped") == 1);
    for (int round = 0; round < 3; round++) {
        p.sa.send_frame();
        p.sb.send_frame();
        p.sa.receive_and_advance();
        p.sb.receive_and_advance();
    }
    CHECK(p.a.tick_count() == 3);
    CHECK(p.b.tick_count() == 3);
    CHECK(p.x_in(p.a) == 0.0f);
    CHECK(p.a.compute_sync_checksum() == p.b.compute_sync_checksum());
}

// --- TCP --------------------------------------------------------------------

#ifndef _WIN32

namespace {

/// A peer that does not speak our protocol.
struct RawPeer {
    int fd = -1;
    explicit RawPeer(u16 port) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof(to)) == 0);
#ifdef SO_NOSIGPIPE
        int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    }
    ~RawPeer() { if (fd >= 0) ::close(fd); }
    bool send(const std::vector<u8>& bytes) const {
        return ::send(fd, bytes.data(), bytes.size(), 0) ==
               static_cast<ssize_t>(bytes.size());
    }
    /// Close with a reset, as a crashed or killed game does.
    void reset() {
        const linger hard{1, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_LINGER, &hard, sizeof(hard));
        ::close(fd);
        fd = -1;
    }
};

/// Pump `host` until `done`, for up to ten seconds of a loaded machine.
template <typename Done>
bool pump(TcpTransport& host, std::vector<std::vector<u8>>& got, Done done) {
    for (int i = 0; i < 2000; i++) {
        for (auto& m : host.receive()) got.push_back(std::move(m));
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

std::vector<u8> framed(size_t size, u32 claimed) {
    std::vector<u8> out(4 + size, 0xAB);
    std::memcpy(out.data(), &claimed, 4);
    return out;
}

} // namespace

TEST_CASE("TCP: a peer that announces an endless message is disconnected",
          "[hostile][tcp]") {
    const auto host = TcpTransport::host(0);
    REQUIRE(host->ok());
    RawPeer honest(host->port()), hostile(host->port());
    std::vector<std::vector<u8>> got;
    REQUIRE(pump(*host, got, [&] { return host->peer_count() == 2; }));

    LogLines log;
    REQUIRE(hostile.send(framed(1000, kMaxMessageBytes + 1)));
    CHECK(pump(*host, got, [&] { return host->peer_count() == 1; }));
    CHECK(log.naming("[net] 127.0.0.1:", "connection closed") == 1);

    // The longest message still arrives, from the peer that is left.
    REQUIRE(honest.send(framed(kMaxMessageBytes, kMaxMessageBytes)));
    CHECK(pump(*host, got, [&] { return got.size() == 1; }));
    CHECK(got.at(0).size() == kMaxMessageBytes);
}

TEST_CASE("TCP: sending to a peer that has gone does not end the process",
          "[hostile][tcp]") {
    const auto host = TcpTransport::host(0);
    REQUIRE(host->ok());
    RawPeer peer(host->port());
    std::vector<std::vector<u8>> got;
    REQUIRE(pump(*host, got, [&] { return host->peer_count() == 1; }));
    LogLines log;
    peer.reset();
    // No receive() in between: that is the window the game has as well.
    for (int i = 0; i < 200 && host->peer_count() == 1; i++) {
        host->broadcast({1, 2, 3});
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(host->peer_count() == 0);
    CHECK(log.naming("[net] connection to 127.0.0.1:", "lost") == 1);
}

TEST_CASE("TCP: peers that never stop sending do not hold receive()",
          "[hostile][tcp]") {
    const auto host = TcpTransport::host(0);
    REQUIRE(host->ok());
    // Three of them, so that one is always ahead of the reader.
    std::vector<std::unique_ptr<RawPeer>> peers;
    for (int i = 0; i < 3; i++) peers.push_back(std::make_unique<RawPeer>(host->port()));
    std::vector<std::vector<u8>> got;
    REQUIRE(pump(*host, got, [&] { return host->peer_count() == 3; }));

    std::atomic<bool> stop{false};
    std::atomic<int> sending{0}, finished{0};
    std::vector<std::thread> flood;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    for (const auto& peer : peers)
        flood.emplace_back([&, raw = peer.get()] {
            const auto message = framed(60000, 60000);
            sending++;
            // It reads what the host relays, so that only its sending counts.
            std::vector<u8> sink(1 << 20);
            while (!stop && std::chrono::steady_clock::now() < until) {
                if (!raw->send(message)) break;
                while (::recv(raw->fd, sink.data(), sink.size(), MSG_DONTWAIT) > 0) {}
            }
            finished++;
        });
    while (sending < 3) std::this_thread::yield();
    size_t received = 0;
    for (int i = 0; i < 20; i++) received += host->receive().size();
    // Twenty calls returned long before the senders would have stopped.
    CHECK(std::chrono::steady_clock::now() < until);
    stop = true;
    // A writer may be waiting for room.
    while (finished < 3) received += host->receive().size();
    for (auto& t : flood) t.join();
    CHECK(received > 0);
}

TEST_CASE("TCP: a peer that never reads does not hold broadcast()",
          "[hostile][tcp]") {
    const auto host = TcpTransport::host(0);
    REQUIRE(host->ok());
    RawPeer silent(host->port()), reader(host->port());
    std::vector<std::vector<u8>> got;
    REQUIRE(pump(*host, got, [&] { return host->peer_count() == 2; }));
    LogLines log;
    std::vector<u8> sink(1 << 20);
    size_t read = 0, sent = 0;
    // The system's own buffers take a few megabytes before our queue fills.
    for (int i = 0; i < 1000 && host->peer_count() == 2; i++) {
        host->broadcast(std::vector<u8>(60000, 1));
        sent += 60004;
        for (ssize_t n; (n = ::recv(reader.fd, sink.data(), sink.size(), MSG_DONTWAIT)) > 0;)
            read += static_cast<size_t>(n);
    }
    CHECK(host->peer_count() == 1);
    CHECK(log.naming("[net] 127.0.0.1:", "stopped reading") == 1);
    // The peer that does read gets every byte.
    for (int i = 0; i < 2000 && read < sent; i++) {
        host->receive();
        for (ssize_t n; (n = ::recv(reader.fd, sink.data(), sink.size(), MSG_DONTWAIT)) > 0;)
            read += static_cast<size_t>(n);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(read == sent);
}

TEST_CASE("TCP: descriptor numbers past select()'s limit work",
          "[hostile][tcp]") {
    rlimit old{};
    REQUIRE(::getrlimit(RLIMIT_NOFILE, &old) == 0);
    rlimit more = old;
    more.rlim_cur = FD_SETSIZE + 64;
    if (old.rlim_cur < more.rlim_cur)
        REQUIRE(::setrlimit(RLIMIT_NOFILE, &more) == 0);
    const auto host = TcpTransport::host(0);
    REQUIRE(host->ok());
    std::vector<int> used;
    for (int fd = 0; fd < FD_SETSIZE;) {
        fd = ::dup(STDOUT_FILENO);
        if (fd < 0) break;
        used.push_back(fd);
    }
    REQUIRE(used.back() >= FD_SETSIZE);
    {
        RawPeer peer(host->port());
        std::vector<std::vector<u8>> got;
        CHECK(pump(*host, got, [&] { return host->peer_count() == 1; }));
        REQUIRE(peer.send(framed(3, 3)));
        CHECK(pump(*host, got, [&] { return got.size() == 1; }));
    }
    for (const int fd : used) ::close(fd);
    ::setrlimit(RLIMIT_NOFILE, &old);
}

#endif // _WIN32
