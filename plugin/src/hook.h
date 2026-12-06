// Per-frame hook: redirects the rel32 of one 5-byte `E8 rel32` call
// instruction (in speed.exe v1.3: main's `call MainLoop` at 0x66667D, see
// docs/recon/hooks.md) to a small assembly stub. The stub saves all general
// registers, flags, the x87 control word and MXCSR, runs the frame callback
// (with a default FPU control word, C++ exceptions contained), restores
// everything and tail-jumps to the original target, so the original call sees
// exactly the same stack, arguments and FPU state as before.
//
// The only write to game memory is the 4-byte rel32 of that call, made after
// validating the expected original bytes, and undone by remove_frame_hook().
#pragma once
#include <cstdint>
#include <string>

#include "mem.h"

namespace nfsrl {

using FrameCallback = void (*)();

// Fails (and writes nothing) unless `site` holds E8 rel32 whose target is
// `expected_target`, or if a frame hook is already installed.
bool install_frame_hook(const IMemory& m, uint32_t site, uint32_t expected_target, FrameCallback cb,
                        std::string& err);
// Restores the original rel32 if the site still points at our stub.
// Returns true if nothing is installed afterwards.
bool remove_frame_hook(std::string& err);
bool frame_hook_installed();
// Number of C++ exceptions caught from the callback since load.
long frame_hook_exceptions();

}  // namespace nfsrl
