// Unit tests for patterns.hpp (moved here from the Wiistero library's tests/unit/test_api.cpp together with the header).
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "patterns.hpp"
#include "wiistero/wiistero.hpp"

using namespace wiistero;
using namespace wiistero::patterns;

static int g_failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::printf("    CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)
#define CHECK_EQ(a, b)                                                                          \
    do {                                                                                        \
        auto&& _a = (a);                                                                        \
        auto&& _b = (b);                                                                        \
        if (!(_a == _b)) {                                                                      \
            std::printf("    CHECK_EQ FAILED %s:%d: %s == %s\n", __FILE__, __LINE__, #a, #b);   \
            g_failures++;                                                                       \
        }                                                                                       \
    } while (0)

static void host_election_is_deterministic() {
    HostElection a("peerB"), b("peerC");
    std::vector<std::string> hostsA;
    a.onHostChanged = [&](const std::string& h) { hostsA.push_back(h); };
    a.peerJoined("peerC");
    a.peerJoined("peerA");
    b.peerJoined("peerA");
    b.peerJoined("peerB");
    CHECK_EQ(a.host(), std::string("peerA"));
    CHECK_EQ(a.host(), b.host());
    CHECK(!a.isHost());
    a.peerLeft("peerA"); // host migration
    CHECK_EQ(a.host(), std::string("peerB"));
    CHECK(a.isHost());
    CHECK(!hostsA.empty() && hostsA.back() == "peerB");
    HostElection e("z", HostElection::Rule::EarliestJoined);
    e.peerJoined("a");
    CHECK_EQ(e.host(), std::string("z")); // self joined first
}

static void relay_fallback_forwards_through_direct_peers() {
    // A <-> B <-> C ; A and C are not directly connected.
    struct Node {
        std::unique_ptr<RelayFallback> rf;
        std::vector<std::string> got;
    };
    std::map<std::string, Node> nodes;
    int counter = 0;
    std::vector<std::pair<std::string, std::pair<std::string, Json>>> wire; // (dest, (via, env))
    auto make = [&](const std::string& id) {
        nodes[id].rf = std::make_unique<RelayFallback>(
            id, [&, id](const std::string& to, const Json& env) { wire.push_back({to, {id, env}}); },
            [&] { return "m" + std::to_string(counter++); });
        nodes[id].rf->onDeliver = [&, id](const std::string& from, const std::string& type, const Json& data) {
            nodes[id].got.push_back(from + ":" + type + ":" + data.dump());
        };
    };
    make("A"); make("B"); make("C");
    nodes["A"].rf->directPeerJoined("B");
    nodes["B"].rf->directPeerJoined("A");
    nodes["B"].rf->directPeerJoined("C");
    nodes["C"].rf->directPeerJoined("B");
    auto pump = [&] {
        for (int i = 0; i < 20 && !wire.empty(); i++) {
            auto batch = wire;
            wire.clear();
            for (auto& w : batch) nodes[w.first].rf->receive(w.second.first, w.second.second);
        }
    };
    CHECK(nodes["A"].rf->send("C", "hello", Json("x")));
    pump();
    CHECK_EQ(nodes["C"].got.size(), size_t(1));
    CHECK_EQ(nodes["C"].got[0], std::string("A:hello:\"x\""));
    CHECK(nodes["A"].got.empty() && nodes["B"].got.empty());
    // duplicate envelope is ignored
    Json env = Json::object();
    env.set("id", "dup"); env.set("ttl", 3); env.set("from", "A"); env.set("to", "C"); env.set("type", "t"); env.set("data", 1);
    nodes["C"].rf->receive("B", env);
    nodes["C"].rf->receive("B", env);
    CHECK_EQ(nodes["C"].got.size(), size_t(2));
    // ttl exhaustion
    Json dead = env;
    dead.set("id", "ttl1"); dead.set("ttl", 1); dead.set("to", "Z");
    wire.clear();
    nodes["B"].rf->receive("A", dead);
    CHECK(wire.empty());
    // nobody connected: cannot send
    RelayFallback lonely("L", [](const std::string&, const Json&) {}, [] { return std::string("id"); });
    CHECK(!lonely.send("Q", "t", Json(1)));
}

static void heartbeat_detects_stale_peers() {
    uint64_t now = 0;
    std::set<std::string> responsive = {"good"};
    PeerHeartbeat hb(
        [&](const std::string& id, uint32_t, std::function<void(bool, uint32_t)> done) { done(responsive.count(id) > 0, 42); },
        [&] { return now; });
    std::vector<std::string> stale;
    hb.onStale = [&](const std::string& id) { stale.push_back(id); };
    hb.addPeer("good");
    hb.addPeer("bad");
    for (now = 0; now <= 13000; now += 500) hb.update();
    CHECK_EQ(stale.size(), size_t(1));
    CHECK_EQ(stale[0], std::string("bad"));
    CHECK(hb.rtt("good").has_value() && *hb.rtt("good") == 42);
}

int main() {
    struct { const char* name; void (*fn)(); } tests[] = {
        {"host_election_is_deterministic", host_election_is_deterministic},
        {"relay_fallback_forwards_through_direct_peers", relay_fallback_forwards_through_direct_peers},
        {"heartbeat_detects_stale_peers", heartbeat_detects_stale_peers},
    };
    for (auto& t : tests) {
        int before = g_failures;
        t.fn();
        std::printf("[ %s ] %s\n", g_failures == before ? "  OK  " : " FAIL ", t.name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
