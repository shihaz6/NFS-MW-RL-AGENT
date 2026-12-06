#include <winsock2.h>
#include <ws2tcpip.h>

#include "server.h"

#include <string>

#include "log.h"

namespace nfsrl {

namespace {

// Kernel send buffer of the accepted client socket. Small on purpose: about
// 8-16 state lines (400-900 bytes each), so the plugin-side backlog of old
// frames stays bounded and a slow client gets fresh frames. (The client's own
// receive buffer is outside the plugin's control.)
constexpr int CLIENT_SNDBUF_BYTES = 8 * 1024;
constexpr size_t MAX_COMMAND_LINE = 64 * 1024;

SOCKET open_listener(const std::string& ip, uint16_t port, int& err) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        err = WSAGetLastError();
        return s;
    }
    BOOL excl = TRUE;  // nobody else may bind the same port while we hold it
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof excl);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) != 1) a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (sockaddr*)&a, sizeof a) != 0 || listen(s, 4) != 0) {
        err = WSAGetLastError();
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

}  // namespace

TcpServer::TcpServer() {
    ev_stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ev_frame_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ev_listening_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

TcpServer::~TcpServer() {
    stop();
    if (ev_stop_) CloseHandle(ev_stop_);
    if (ev_frame_) CloseHandle(ev_frame_);
    if (ev_listening_) CloseHandle(ev_listening_);
}

bool TcpServer::start(uint16_t port, const char* bind_ip) {
    if (thread_) return true;
    if (!ev_stop_ || !ev_frame_ || !ev_listening_) return false;
    want_port_ = port;
    bind_ip_ = bind_ip ? bind_ip : "127.0.0.1";
    ResetEvent(ev_stop_);
    ResetEvent(ev_listening_);
    thread_ = CreateThread(nullptr, 0, &TcpServer::thread_entry, this, 0, nullptr);
    return thread_ != nullptr;
}

void TcpServer::stop() {
    if (!thread_) return;
    SetEvent(ev_stop_);
    if (WaitForSingleObject(thread_, 5000) != WAIT_OBJECT_0)
        log_line("server: thread did not stop within 5 s");
    CloseHandle(thread_);
    thread_ = nullptr;
    ResetEvent(ev_listening_);
}

uint64_t TcpServer::publish(const std::string& line) {
    uint64_t seq = frames_.try_put(line);
    if (ev_frame_) SetEvent(ev_frame_);
    return seq;
}

uint64_t TcpServer::publish_state(const GameState& s, bool* encode_failed) {
    uint64_t seq = nfsrl::publish_state(s, latch_, frames_, encode_failed);
    if (seq && ev_frame_) SetEvent(ev_frame_);
    return seq;
}

bool TcpServer::poll_command(Command& out) { return commands_.try_pop(out); }

bool TcpServer::wait_listening(int timeout_ms) const {
    return WaitForSingleObject(ev_listening_, (DWORD)timeout_ms) == WAIT_OBJECT_0;
}

TcpServer::Stats TcpServer::stats() const {
    Stats s;
    s.published = frames_.published();
    s.dropped_busy = frames_.dropped_busy();
    s.sent = sent_;
    s.clients = clients_;
    s.bad_commands = bad_commands_;
    s.bytes_sent = (long long)InterlockedCompareExchange64(const_cast<volatile LONG64*>(&bytes_sent_), 0, 0);
    s.client_connected = connected_ != 0;
    return s;
}

__attribute__((force_align_arg_pointer)) DWORD WINAPI TcpServer::thread_entry(LPVOID self) {
    static_cast<TcpServer*>(self)->run();
    return 0;
}

void TcpServer::run() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        log_line("server: WSAStartup failed; no TCP server this session");
        return;
    }
    WSAEVENT ev_ls = WSACreateEvent(), ev_cs = WSACreateEvent();
    SOCKET ls = INVALID_SOCKET, cs = INVALID_SOCKET;
    bool bind_error_logged = false;
    std::string out, in;
    size_t off = 0;
    bool blocked = false;
    uint64_t seen = 0;
    long session_sent = 0;

    auto close_client = [&](const char* why) {
        closesocket(cs);
        cs = INVALID_SOCKET;
        WSAResetEvent(ev_cs);
        InterlockedExchange(&connected_, 0);
        log_line("server: client disconnected (%s), %ld lines sent this session", why, session_sent);
        out.clear();
        in.clear();
        off = 0;
        blocked = false;
    };

    auto handle_lines = [&]() {
        size_t nl;
        while ((nl = in.find('\n')) != std::string::npos) {
            std::string line = in.substr(0, nl);
            in.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            Command c;
            if (parse_command(line, c)) {
                commands_.push(c);
            } else if (InterlockedIncrement(&bad_commands_) <= 5) {
                log_line("server: ignoring malformed command (%u bytes)", (unsigned)line.size());
            }
        }
        if (in.size() > MAX_COMMAND_LINE) {
            in.clear();
            InterlockedIncrement(&bad_commands_);
            log_line("server: discarded an over-long command line");
        }
    };

    for (;;) {
        if (ls == INVALID_SOCKET) {
            int err = 0;
            ls = open_listener(bind_ip_, want_port_, err);
            if (ls == INVALID_SOCKET) {
                if (!bind_error_logged) {
                    log_line("server: cannot listen on %s:%u (WSA error %d); retrying every second",
                             bind_ip_.c_str(), (unsigned)want_port_, err);
                    bind_error_logged = true;
                }
                if (WaitForSingleObject(ev_stop_, 1000) == WAIT_OBJECT_0) break;
                continue;
            }
            WSAEventSelect(ls, ev_ls, FD_ACCEPT);
            sockaddr_in a{};
            int alen = sizeof a;
            getsockname(ls, (sockaddr*)&a, &alen);
            InterlockedExchange(&bound_port_, ntohs(a.sin_port));
            SetEvent(ev_listening_);
            log_line("server: listening on %s:%ld", bind_ip_.c_str(), bound_port_);
        }

        HANDLE hs[4] = {ev_stop_, ev_frame_, ev_ls, ev_cs};
        WaitForMultipleObjects(cs != INVALID_SOCKET ? 4 : 3, hs, FALSE, 1000);
        if (WaitForSingleObject(ev_stop_, 0) == WAIT_OBJECT_0) break;

        WSANETWORKEVENTS ne;
        if (WSAEnumNetworkEvents(ls, ev_ls, &ne) == 0 && (ne.lNetworkEvents & FD_ACCEPT)) {
            SOCKET ns = accept(ls, nullptr, nullptr);
            if (ns != INVALID_SOCKET) {
                if (cs != INVALID_SOCKET) close_client("replaced by a new connection");
                cs = ns;
                WSAEventSelect(cs, ev_cs, FD_READ | FD_WRITE | FD_CLOSE);  // also makes it non-blocking
                BOOL nodelay = TRUE;
                setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, (const char*)&nodelay, sizeof nodelay);
                int sndbuf = CLIENT_SNDBUF_BYTES;
                setsockopt(cs, SOL_SOCKET, SO_SNDBUF, (const char*)&sndbuf, sizeof sndbuf);
                session_sent = 0;
                InterlockedIncrement(&clients_);
                InterlockedExchange(&connected_, 1);
                log_line("server: client connected");
            }
        }

        if (cs == INVALID_SOCKET) {
            // No client: consume (discard) frames so the collision latch is
            // released instead of carrying an old event to the next client.
            std::string discard;
            frames_.take_if_newer(seen, discard);
            continue;
        }
        bool closed = false;
        const char* why = "closed by peer";
        if (WSAEnumNetworkEvents(cs, ev_cs, &ne) == 0) {
            if (ne.lNetworkEvents & FD_WRITE) blocked = false;
            if (ne.lNetworkEvents & (FD_READ | FD_CLOSE)) {
                char buf[4096];
                for (;;) {
                    int k = recv(cs, buf, sizeof buf, 0);
                    if (k > 0) {
                        in.append(buf, (size_t)k);
                        handle_lines();
                        continue;
                    }
                    if (k == 0) {
                        closed = true;
                    } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
                        closed = true;
                        why = "receive error";
                    }
                    break;
                }
            }
            if (ne.lNetworkEvents & FD_CLOSE) closed = true;
        }
        // Send the newest frame; whole lines only, intermediate frames dropped.
        while (!closed && !blocked) {
            if (off >= out.size()) {
                out.clear();
                off = 0;
                if (!frames_.take_if_newer(seen, out)) break;
            }
            int k = send(cs, out.data() + off, (int)(out.size() - off), 0);
            if (k > 0) {
                off += (size_t)k;
                InterlockedExchangeAdd64(&bytes_sent_, k);
                if (off >= out.size()) {
                    InterlockedIncrement(&sent_);
                    ++session_sent;
                }
            } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
                blocked = true;  // resume on FD_WRITE
            } else {
                closed = true;
                why = "send error";
            }
        }
        if (closed) close_client(why);
    }

    if (cs != INVALID_SOCKET) close_client("server stopping");
    if (ls != INVALID_SOCKET) closesocket(ls);
    WSACloseEvent(ev_ls);
    WSACloseEvent(ev_cs);
    WSACleanup();
    log_line("server: stopped");
}

}  // namespace nfsrl
