// Hand-off between the game thread and the server thread.
//
// LatestMailbox: one slot, newest frame wins. The producer (game thread) never
// waits: it uses a try-lock and, in the rare case the consumer is in its O(1)
// swap at that instant, drops that frame (the next frame replaces it anyway).
// The consumer only ever takes the newest frame, so a slow client gets fresh
// state with old frames dropped instead of a growing backlog.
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

    // Producer. Returns false if the frame was dropped (consumer busy).
    bool try_put(std::string line) {
        if (!TryAcquireSRWLockExclusive(&lock_)) {
            InterlockedIncrement(&dropped_busy_);
            return false;
        }
        slot_.swap(line);
        ++seq_;
        ReleaseSRWLockExclusive(&lock_);
        InterlockedIncrement(&published_);
        return true;  // the previous slot content is freed here, outside the lock
    }

    // Consumer. If a frame newer than `seen` exists, moves it into `out`.
    bool take_if_newer(uint64_t& seen, std::string& out) {
        AcquireSRWLockExclusive(&lock_);
        bool fresh = seq_ != seen && !slot_.empty();
        if (fresh) {
            out.swap(slot_);
            slot_.clear();
            seen = seq_;
        }
        ReleaseSRWLockExclusive(&lock_);
        return fresh;
    }

    long published() const { return published_; }
    long dropped_busy() const { return dropped_busy_; }

private:
    SRWLOCK lock_;
    std::string slot_;
    uint64_t seq_ = 0;
    volatile long published_ = 0;
    volatile long dropped_busy_ = 0;
};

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
