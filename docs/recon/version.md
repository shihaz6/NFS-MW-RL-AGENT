# Recon: game version

Date: 2026-12-07. Binary inspected: `D:\nfsmw-rl\game\speed.exe` (the working copy; the original install was not touched).
The game was not launched for this step. Everything below comes from hashing the file and reading its PE header.

## Identity

| Property | Value |
|---|---|
| Size | 6,029,312 bytes |
| SHA-256 | `80774c2e5d619b4f120b48d4462896fd504c263399d203a238769cffde1d253c` |
| SHA-1 | `eb0a5d2c505ca0f18dee1c33988a1de413a0c824` |
| MD5 | `c0516b485065fabdd69579816b5df763` |
| PE machine | 0x14C (x86, 32-bit) |
| PE timestamp | 0x438E4D8C = 2005-12-01 01:06:20 UTC |
| Image base | 0x00400000 |
| Entry point | 0x007C4040 (RVA 0x3C4040) |
| SizeOfImage | 0x678E4E |
| DllCharacteristics | 0x0000 (no DYNAMIC_BASE, so no ASLR: absolute addresses are stable from run to run) |
| Version resource | none (FileVersion and ProductVersion are empty) |

Sections (VA, virtual size, raw size):

| Name | VA | VSize | RawSize |
|---|---|---|---|
| .text | 0x401000 | 0x48E2A5 | 0x48F000 |
| .rdata | 0x890000 | 0x5971D | 0x5A000 |
| .data | 0x8EA000 | 0xDCE10 | 0x24000 |
| .rsrc | 0x9C7000 | 0x7064E | 0x71000 |
| (unnamed) | 0xA38000 | 0x40E4E | 0x41000 |

The `.text` raw size equals its virtual size, so the code is stored unpacked on disk. That allowed the static disassembly used in `addresses.md` and `hooks.md`.

## Verdict: patch 1.3 (confirmed)

- The size matches the expected 1.3 size (6,029,312 bytes).
- The full SHA-256 matches the hash that an independent v1.3 ASI mod publishes as its required binary:
  NFS_MW_SplitScreenMOD README, "NFS Most Wanted PC v1.3 (speed.exe, 6,029,312 bytes, SHA-256 80774c2e5d619b4f120b48d4462896fd504c263399d203a238769cffde1d253c)".
  Source: https://github.com/Abdullah374/NFS_MW_SplitScreenMOD (README.md and src/game.h).
- The segment layout matches the `SPEED_EXE_1_3` target of the NFS:MW decompilation project (.text 0x401000 to 0x890000, .data ending at 0x9C7000).
  Source: https://github.com/dbalatoni13/nfsmw/blob/main/config/SPEED_EXE_1_3/symbols.json (the `segments` block).
- Spot checks: the 1.3 addresses used by the community resolve to sensible code and data in this file. For example, `Tweak_GameSpeed` at 0x901B1C holds the float 1.0, `PVehicle::GetSpeed` at 0x6881B0 is `fld [ecx+0x70]; ret`, and `MainLoop` is called from 0x66667D. See `addresses.md`.

## Consequences

- All address sources used in recon target v1.3 `speed.exe`, so no other build's tables are needed.
- The plugin must refuse to patch anything unless `speed.exe` is this exact build. Recommended check: compare the 8 bytes at 0x663D30 (`MainLoop` entry, `e8 0b 91 df ff e8 16 39`) and the 4-byte vtable slot at 0x8AC668 (holds 0x006A8870), or hash the file at startup.
- The executable is a no-DRM 1.3 image (unpacked `.text`, extra unnamed section). That is expected for this copy. It does not change any address.
