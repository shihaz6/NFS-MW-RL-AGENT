// TCP server (plugin = server, default 127.0.0.1:5555) on its own thread.
//
// Game-thread API (publish, poll_command) never touches a socket and never
// waits: frames go through a newest-wins mailbox, commands come back through a
// bounded queue. One client at a time; a new connection replaces the old one.
// If the client disconnects or stalls, the game keeps running and frames are
// simply dropped.
#pragma once
#include <windows.h>

#include <cstdint>
#include <string>

#include "mailbox.h"
#include "protocol.h"

namespace nfsrl {

class TcpServer {
public:
    TcpServer();
    ~TcpServer();
    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    // Spawns the server thread (bind/listen happen there; a busy port is
    // retried every second and logged). port 0 = ephemeral (tests).
    // Safe to call from DllMain: no Winsock call is made on this thread.
    bool start(uint16_t port = 5555, const char* bind_ip = "127.0.0.1");
    // Signals the thread and joins it. Not for DllMain (loader lock).
    void stop();

    // Game thread: hand one encoded state line to the server. Never blocks.
    // Returns the mailbox sequence number, 0 if the frame was dropped.
    uint64_t publish(const std::string& line);
    // Game thread: latch `collided` until handed over, encode and publish
    // (see publish_state in mailbox.h). Never blocks.
    uint64_t publish_state(const GameState& s, bool* encode_failed = nullptr);
    // Game thread: next received command, if any. Never blocks.
    bool poll_command(Command& out);

    // Test helper: waits until the listener is bound.
    bool wait_listening(int timeout_ms) const;
    uint16_t port() const { return (uint16_t)bound_port_; }

    struct Stats {
        long published = 0;      // frames handed in by the game thread
        long dropped_busy = 0;   // frames dropped at publish (consumer in its swap)
        long sent = 0;           // whole lines written to a client
        long clients = 0;        // connections accepted
        long bad_commands = 0;   // unparsable command lines
        long long bytes_sent = 0;  // bytes accepted by send() in total
        bool client_connected = false;
    };
    Stats stats() const;

private:
    static DWORD WINAPI thread_entry(LPVOID self);
    void run();

    LatestMailbox frames_;
    CommandQueue commands_;
    CollisionLatch latch_;  // game thread only
    HANDLE thread_ = nullptr;
    HANDLE ev_stop_ = nullptr;
    HANDLE ev_frame_ = nullptr;
    HANDLE ev_listening_ = nullptr;
    uint16_t want_port_ = 5555;
    std::string bind_ip_ = "127.0.0.1";
    volatile long bound_port_ = 0;
    volatile long sent_ = 0, clients_ = 0, bad_commands_ = 0, connected_ = 0;
    volatile LONG64 bytes_sent_ = 0;
};

}  // namespace nfsrl
