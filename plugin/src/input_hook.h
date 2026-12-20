// Per-sim-step input hook. SimSystem::OnTask pushes the function pointer of
// DoFetchInput (0x6E8AC0) and calls ForEach(IInputPlayer) (docs/recon/hooks.md,
// section 1):
//
//   0x6F0F0F  68 C0 8A 6E 00   push 0x6E8AC0
//   0x6F0F14  E8 E7 F0 FF FF   call 0x6F0000        ; ForEach, cdecl: call fn(player) per input
//
// This rewrites only the imm32 of that push so ForEach calls our stub instead.
// The stub runs the original function first (the game reads the keyboard into
// the player's input), then calls the callback, which overwrites the agent's
// fields (Controls::inject). It works for any cdecl or stdcall original: the
// stub swaps the return address and later jumps to the caller's saved one, so
// the stack looks exactly as after a normal return. A nested entry (the stub
// entered again before the outer call returns) just passes through.
//
// The only write to game memory is those 4 bytes, validated first and undone
// by remove_input_hook().
#pragma once
#include <cstdint>
#include <string>

#include "mem.h"

namespace nfsrl {

using InputCallback = void (*)();

// Fails (and writes nothing) unless `site` holds `68 imm32` with imm32 ==
// expected_fn, or if an input hook is already installed.
bool install_input_hook(const IMemory& m, uint32_t site, uint32_t expected_fn, InputCallback cb,
                        std::string& err);
// Restores the original imm32 if the site still points at our stub.
// Returns true if nothing is installed afterwards.
bool remove_input_hook(std::string& err);
bool input_hook_installed();
// Number of C++ exceptions caught from the callback since load.
long input_hook_exceptions();

}  // namespace nfsrl
