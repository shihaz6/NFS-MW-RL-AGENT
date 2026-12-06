// Offline tests of the mailbox, the command queue and the TCP server thread.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <string>
#include <vector>

#include "../src/mailbox.h"
#include "../src/protocol.h"
#include "../src/server.h"
#include "test_util.h"

using namespace nfsrl;

namespace {

void test_latest_mailbox() {
    LatestMailbox mb;
    uint64_t seen = 0;
    std::string out;
    CHECK(!mb.take_if_newer(seen, out));  // empty
    CHECK(mb.try_put("a\n"));
    CHECK(mb.try_put("b\n"));  // overwrites: old frames are dropped
    CHECK(mb.take_if_newer(seen, out) && out == "b\n");
    CHECK(!mb.take_if_newer(seen, out));  // nothing newer
    CHECK(mb.try_put("c\n"));
    CHECK(mb.take_if_newer(seen, out) && out == "c\n");
    CHECK(mb.published() == 3);
}

void test_command_queue() {
    CommandQueue q(4);
    Command c;
    CHECK(!q.try_pop(c));
    for (int i = 0; i < 6; ++i) {
        Command in;
        in.type = CommandType::Timescale;
        in.timescale = i;
        q.push(in);
    }
    CHECK(q.dropped() == 2);  // bounded: oldest dropped
    CHECK(q.try_pop(c) && c.timescale == 2);
    CHECK(q.try_pop(c) && c.timescale == 3);
    CHECK(q.try_pop(c) && c.timescale == 4);
    CHECK(q.try_pop(c) && c.timescale == 5);
    CHECK(!q.try_pop(c));
}

// ---- collision latch (fix round 1, finding 1) -----------------------------
GameState frame_state(long long f, bool collided, const char* rs = "running") {
    GameState g;
    g.frame = f;
    g.collided = collided;
    g.race_state = rs;
    return g;
}

bool take(LatestMailbox& mb, uint64_t& seen, GameState& out) {
    std::string line;
    return mb.take_if_newer(seen, line) && parse_state(line, out);
}

void test_collision_latch_slow_consumer() {
    LatestMailbox mb;
    CollisionLatch latch;
    uint64_t seen = 0;
    GameState p;
    // collided frame, then more frames before the consumer takes anything
    CHECK(publish_state(frame_state(1, true), latch, mb) != 0);
    for (int f = 2; f <= 5; ++f) CHECK(publish_state(frame_state(f, false), latch, mb) != 0);
    CHECK(take(mb, seen, p) && p.frame == 5 && p.collided);  // latched until handed over
    CHECK(publish_state(frame_state(6, false), latch, mb) != 0);
    CHECK(take(mb, seen, p) && p.frame == 6 && !p.collided);  // cleared once taken
    CHECK(publish_state(frame_state(7, false), latch, mb) != 0);
    CHECK(take(mb, seen, p) && p.frame == 7 && !p.collided);
}

void test_collision_latch_fast_consumer_sees_each_once() {
    LatestMailbox mb;
    CollisionLatch latch;
    uint64_t seen = 0;
    std::vector<long long> collided_frames;
    for (int f = 1; f <= 20; ++f) {
        bool c = (f == 3 || f == 4 || f == 10);
        CHECK(publish_state(frame_state(f, c), latch, mb) != 0);
        GameState p;
        CHECK(take(mb, seen, p) && p.frame == f);
        if (p.collided) collided_frames.push_back(p.frame);
    }
    CHECK(collided_frames.size() == 3);
    if (collided_frames.size() == 3)
        CHECK(collided_frames[0] == 3 && collided_frames[1] == 4 && collided_frames[2] == 10);
}

void test_collision_latch_cleared_outside_running() {
    LatestMailbox mb;
    CollisionLatch latch;
    uint64_t seen = 0;
    GameState p;
    publish_state(frame_state(1, true), latch, mb);  // never taken
    publish_state(frame_state(2, false, "countdown"), latch, mb);  // restart
    CHECK(take(mb, seen, p) && p.frame == 2 && !p.collided);
    publish_state(frame_state(3, false), latch, mb);
    CHECK(take(mb, seen, p) && p.frame == 3 && !p.collided);
}

void test_publish_returns_seq_and_taken_seq() {
    LatestMailbox mb;
    uint64_t a = mb.try_put("a\n"), b = mb.try_put("b\n");
    CHECK(a != 0 && b == a + 1);
    CHECK(mb.taken_seq() == 0);
    uint64_t seen = 0;
    std::string out;
    CHECK(mb.take_if_newer(seen, out) && mb.taken_seq() == b);
}

SOCKET connect_to(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (sockaddr*)&a, sizeof a) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    DWORD tmo = 3000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
    return s;
}

// Reads whole lines until `want` lines or timeout/EOF.
std::vector<std::string> read_lines(SOCKET s, size_t want, std::string& buf) {
    std::vector<std::string> lines;
    char tmp[8192];
    while (lines.size() < want) {
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos && lines.size() < want) {
            lines.push_back(buf.substr(0, nl + 1));
            buf.erase(0, nl + 1);
        }
        if (lines.size() >= want) break;
        int n = recv(s, tmp, sizeof tmp, 0);
        if (n <= 0) break;
        buf.append(tmp, (size_t)n);
    }
    return lines;
}

std::string state_line(long long frame) {
    GameState g;
    g.frame = frame;
    g.race_state = "running";
    for (int i = 0; i < 7; ++i) g.rivals.push_back({1.0 * i, 2.0, 3.0, 40.0, 0.5});
    return encode_state(g);
}

void test_server_roundtrip_and_slow_client() {
    TcpServer srv;
    CHECK(srv.start(0));  // ephemeral port
    CHECK(srv.wait_listening(3000));
    uint16_t port = srv.port();
    CHECK(port != 0);

    // publish with no client connected: must not block, frames are dropped
    for (int i = 0; i < 1000; ++i) srv.publish(state_line(i));

    SOCKET c = connect_to(port);
    CHECK(c != INVALID_SOCKET);
    for (int i = 0; i < 300 && !srv.stats().client_connected; ++i) Sleep(10);
    CHECK(srv.stats().client_connected);

    // newest frame is delivered and parses
    std::string buf;
    srv.publish(state_line(5000));
    auto lines = read_lines(c, 1, buf);
    CHECK(lines.size() == 1);
    GameState g;
    CHECK(!lines.empty() && parse_state(lines[0], g) && g.frame >= 999);

    // slow client: publish a burst far faster than it reads. publish() must
    // never block, and the client gets whole lines with old frames dropped.
    const int N = 20000;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    double worst_us = 0;
    for (int i = 0; i < N; ++i) {
        std::string line = state_line(10000 + i);
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        srv.publish(line);
        QueryPerformanceCounter(&b);
        double us = 1e6 * (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart;
        if (us > worst_us) worst_us = us;
    }
    QueryPerformanceCounter(&t1);
    double total_ms = 1e3 * (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart;
    std::printf("  burst: %d publishes in %.1f ms, worst single publish %.1f us\n", N, total_ms, worst_us);
    CHECK(worst_us < 20000.0);  // generous: never waits on the socket
    Sleep(200);
    long long last = -1;
    int got = 0;
    bool all_parse = true, increasing = true;
    for (;;) {
        auto ls = read_lines(c, 1, buf);
        if (ls.empty()) break;
        GameState s;
        if (!parse_state(ls[0], s)) { all_parse = false; break; }
        if (s.frame <= last) increasing = false;
        last = s.frame;
        ++got;
        if (s.frame == 10000 + N - 1) break;
    }
    std::printf("  slow client received %d of %d burst frames, last=%lld\n", got, N, last);
    CHECK(all_parse && increasing);
    CHECK(last == 10000 + N - 1);  // the newest frame always arrives
    CHECK(got < N);                // and old ones were dropped

    // commands from the client reach poll_command (bad lines are ignored)
    const char* cmds =
        "{\"type\":\"action\",\"steer\":0.5,\"throttle\":1,\"brake\":0}\n"
        "garbage\n"
        "{\"type\":\"reset\"}\r\n";
    send(c, cmds, (int)strlen(cmds), 0);
    Command cmd;
    std::vector<Command> got_cmds;
    for (int i = 0; i < 300 && got_cmds.size() < 2; ++i) {
        while (srv.poll_command(cmd)) got_cmds.push_back(cmd);
        Sleep(10);
    }
    CHECK(got_cmds.size() == 2);
    if (got_cmds.size() == 2) {
        CHECK(got_cmds[0].type == CommandType::Action && got_cmds[0].steer == 0.5);
        CHECK(got_cmds[1].type == CommandType::Reset);
    }
    CHECK(srv.stats().bad_commands == 1);

    // client disconnect: the producer keeps running at full speed
    closesocket(c);
    for (int i = 0; i < 300 && srv.stats().client_connected; ++i) {
        srv.publish(state_line(i));
        Sleep(10);
    }
    CHECK(!srv.stats().client_connected);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 5000; ++i) srv.publish(state_line(i));
    QueryPerformanceCounter(&t1);
    total_ms = 1e3 * (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart;
    std::printf("  after disconnect: 5000 publishes in %.1f ms\n", total_ms);
    CHECK(total_ms < 2000.0);

    // a new client can connect again and gets fresh frames
    SOCKET c2 = connect_to(port);
    CHECK(c2 != INVALID_SOCKET);
    for (int i = 0; i < 300 && !srv.stats().client_connected; ++i) Sleep(10);
    srv.publish(state_line(77777));
    std::string buf2;
    bool saw = false;
    for (int i = 0; i < 50 && !saw; ++i) {
        auto ls = read_lines(c2, 1, buf2);
        if (ls.empty()) break;
        GameState s;
        saw = parse_state(ls[0], s) && s.frame == 77777;
        if (!saw) srv.publish(state_line(77777));
    }
    CHECK(saw);

    // a second simultaneous client replaces the first
    SOCKET c3 = connect_to(port);
    CHECK(c3 != INVALID_SOCKET);
    Sleep(200);
    srv.publish(state_line(88888));
    std::string buf3;
    auto l3 = read_lines(c3, 1, buf3);
    CHECK(l3.size() == 1);
    char tmp[64];
    DWORD tmo = 1000;
    setsockopt(c2, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
    int n = 0;
    while ((n = recv(c2, tmp, sizeof tmp, 0)) > 0) {}
    CHECK(n == 0 || n == SOCKET_ERROR);  // old client was closed by the server
    closesocket(c2);
    closesocket(c3);

    srv.stop();
    CHECK(!srv.stats().client_connected);
    CHECK(connect_to(port) == INVALID_SOCKET);  // listener gone after stop
    srv.stop();  // idempotent
}

// ---- plugin-side backlog bound (fix round 1, finding 2) --------------------
// A client that never reads. Its own receive buffer is pinned to 4 KiB so
// the measurement isolates the plugin side. Bytes accepted by send() before
// it would block = client SO_RCVBUF (4 KiB) + plugin SO_SNDBUF (8 KiB, see
// CLIENT_SNDBUF_BYTES in server.cpp) + at most one line that Winsock lets
// overshoot the buffer (~1 KiB here). The assertion allows 24 KiB for
// Windows rounding and in-flight segments; the Windows default send buffer
// (64 KiB, auto-tuned upward) alone would exceed it.
void test_slow_client_backlog_bounded() {
    TcpServer srv;
    CHECK(srv.start(0));
    CHECK(srv.wait_listening(3000));
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int rcv = 4096;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char*)&rcv, sizeof rcv);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(srv.port());
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(s, (sockaddr*)&a, sizeof a) == 0);
    for (int i = 0; i < 300 && !srv.stats().client_connected; ++i) Sleep(10);
    CHECK(srv.stats().client_connected);
    for (int i = 0; i < 4000; ++i) {  // never read; Sleep(1) is ~15.6 ms on the default timer
        srv.publish(state_line(i));
        if (i % 20 == 0) Sleep(1);
    }
    Sleep(200);
    long long b1 = srv.stats().bytes_sent;
    for (int i = 0; i < 200; ++i) {
        srv.publish(state_line(5000 + i));
        if (i % 20 == 0) Sleep(1);
    }
    Sleep(200);
    long long b2 = srv.stats().bytes_sent;
    std::printf("  never-reading client: %lld bytes accepted by send (then %lld), line %u bytes\n", b1, b2,
                (unsigned)state_line(0).size());
    CHECK(b2 > 0);
    CHECK(b2 <= 24 * 1024);
    CHECK(b2 - b1 <= 2048);  // plateaued: no further growth while blocked
    closesocket(s);
    srv.stop();
}

void test_port_in_use_does_not_block() {
    TcpServer a;
    CHECK(a.start(0));
    CHECK(a.wait_listening(3000));
    TcpServer b;
    CHECK(b.start(a.port()));       // bind fails inside the thread, retried
    CHECK(!b.wait_listening(300));  // never listening while the port is taken
    b.publish("x\n");               // still non-blocking
    b.stop();
    a.stop();
}

}  // namespace

int main() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    test_latest_mailbox();
    test_command_queue();
    test_publish_returns_seq_and_taken_seq();
    test_collision_latch_slow_consumer();
    test_collision_latch_fast_consumer_sees_each_once();
    test_collision_latch_cleared_outside_running();
    test_server_roundtrip_and_slow_client();
    test_slow_client_backlog_bounded();
    test_port_in_use_does_not_block();
    WSACleanup();
    return test_summary("server_test");
}
