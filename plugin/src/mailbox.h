// Hand-off between the game thread and the server thread.
//
// LatestMailbox: one slot, newest frame wins. The producer (game thread) never
// waits: it uses a try-lock and, in the rare case the consumer is in its O(1)
// swap at that instant, drops that frame (the next frame replaces it anyway).
// The consumer only ever takes the newest frame, so a slow client gets fresh
// state with old frames dropped instead of a growing backlog.
//
// CollisionLatch + publish_state(): a one-frame `collided` event would be lost
// whenever the consumer skips that frame, so it is latched (sent as true on
// every published frame) until the consumer has taken a frame that carried it.
//
// CommandQueue: bounded FIFO from the server thread to the game thread. The
// game thread pops with a try-lock (never waits); when full the oldest command
// is dropped.
#pragma once
#include <windows.h>

#include <cstdint>
#include <deque>
#include <string>
#include <utility>

#include "protocol.h"

namespace nfsrl {

class LatestMailbox {
public:
    LatestMailbox() { InitializeSRWLock(&lock_); }
    LatestMailbox(const LatestMailbox&) = delete;
    LatestMailbox& operator=(const LatestMailbox&) = delete;

    // Producer. Returns the sequence number the frame was stored under
    // (1, 2, ...), or 0 if it was dropped (consumer busy).
    uint64_t try_put(std::string line) {
        if (!TryAcquireSRWLockExclusive(&lock_)) {
            InterlockedIncrement(&dropped_busy_);
            return 0;
        }
        slot_.swap(line);
        uint64_t seq = ++seq_;
        ReleaseSRWLockExclusive(&lock_);
        InterlockedIncrement(&published_);
        return seq;  // the previous slot content is freed here, outside the lock
    }

    // Consumer. If a frame newer than `seen` exists, moves it into `out`.
    bool take_if_newer(uint64_t& seen, std::string& out) {
        AcquireSRWLockExclusive(&lock_);
        bool fresh = seq_ != seen && !slot_.empty();
        if (fresh) {
            out.swap(slot_);
            slot_.clear();
            seen = seq_;
            InterlockedExchange64(&taken_seq_, (LONG64)seq_);
        }
        ReleaseSRWLockExclusive(&lock_);
        return fresh;
    }

    // Sequence number of the newest frame the consumer has taken (0 = none).
    uint64_t taken_seq() const {
        return (uint64_t)InterlockedCompareExchange64(const_cast<volatile LONG64*>(&taken_seq_), 0, 0);
    }
    long published() const { return published_; }
    long dropped_busy() const { return dropped_busy_; }

private:
    SRWLOCK lock_;
    std::string slot_;
    uint64_t seq_ = 0;
    volatile LONG64 taken_seq_ = 0;
    volatile long published_ = 0;
    volatile long dropped_busy_ = 0;
};

// Game thread only.
class CollisionLatch {
public:
    // Returns the `collided` value to send this frame. `taken_seq` is the
    // mailbox's taken_seq(). Outside running the latch is cleared (a restart
    // or finish must not carry an old collision into the next race).
    bool apply(bool collided_now, uint64_t taken_seq, bool running) {
        if (!running) {
            latched_ = false;
            first_seq_ = 0;
            return false;
        }
        if (latched_ && first_seq_ != 0 && taken_seq >= first_seq_) {
            latched_ = false;  // a frame carrying it was handed to the consumer
            first_seq_ = 0;
        }
        if (collided_now) latched_ = true;
        return latched_;
    }
    // After the put: remembers the first stored frame that carried the latch.
    void published(uint64_t seq) {
        if (latched_ && first_seq_ == 0 && seq != 0) first_seq_ = seq;
    }

private:
    bool latched_ = false;
    uint64_t first_seq_ = 0;
};

// The game thread's per-frame publish step (used by TcpServer and tests):
// latch `collided`, encode, put. Returns the stored sequence number, or 0 if
// nothing was stored (consumer busy, or encode_state failed on a non-finite
// value; then *encode_failed is set).
inline uint64_t publish_state(GameState s, CollisionLatch& latch, LatestMailbox& mb,
                              bool* encode_failed = nullptr) {
    s.collided = latch.apply(s.collided, mb.taken_seq(), s.race_state == "running");
    std::string line = encode_state(s);
    if (encode_failed) *encode_failed = line.empty();
    if (line.empty()) return 0;
    uint64_t seq = mb.try_put(std::move(line));
    latch.published(seq);
    return seq;
}

class CommandQueue {
public:
    explicit CommandQueue(size_t capacity = 256) : cap_(capacity ? capacity : 1) {
        InitializeSRWLock(&lock_);
    }
    CommandQueue(const CommandQueue&) = delete;
    CommandQueue& operator=(const CommandQueue&) = delete;

    // Server thread.
    void push(const Command& c) {
        AcquireSRWLockExclusive(&lock_);
        if (q_.size() >= cap_) {
            q_.pop_front();
            ++dropped_;
        }
        q_.push_back(c);
        ReleaseSRWLockExclusive(&lock_);
    }

    // Game thread: never waits. False if empty or momentarily contended.
    bool try_pop(Command& out) {
        if (!TryAcquireSRWLockExclusive(&lock_)) return false;
        bool ok = !q_.empty();
        if (ok) {
            out = q_.front();
            q_.pop_front();
        }
        ReleaseSRWLockExclusive(&lock_);
        return ok;
    }

    size_t dropped() const { return dropped_; }

private:
    SRWLOCK lock_;
    size_t cap_;
    std::deque<Command> q_;
    size_t dropped_ = 0;
};

}  // namespace nfsrl
