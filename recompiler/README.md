# recompiler/

`switchrecomp/` is **SwitchRecomp v190 by MZ Labs** (upstream commit `713c861`, AGPL-3.0 with the additional terms in `switchrecomp/NOTICE.txt`), vendored so Koppile's changes live in this repo. Keep `NOTICE.txt`, the copyright headers and the SwitchRECOMP startup screen: they're conditions of its license.

Upstream SwitchRecomp only translates 64-bit (AArch64) games. **Pikmin 3 Deluxe is a 32-bit (AArch32) program**, so Koppile adds an A32 backend:

| File | What it does |
| --- | --- |
| `switchrecomp/nxloader.py` | Loads 32-bit NSOs (chosen from `main.npdm`): Elf32 dynamic section and symbols, REL relocations, and `.ARM.exidx` (which MOD0 points at in 32-bit modules) as the list of function starts |
| `switchrecomp/a32.py` | A32 instruction -> C: data processing, multiplies, loads/stores, load/store multiple, branches, exclusives and acquire/release, media instructions, VFP, ARMv8 additions (VSEL, VMAXNM, VRINT, VCVTA, CRC32), CP15 reads (TLS, timer) |
| `switchrecomp/a32neon.py` | The NEON subset the game uses (VLD1/VST1, float and integer 3-register ops, modified immediates, VEXT, VDUP, conversions, by-scalar and long multiplies, shifts) |
| `switchrecomp/codegen_a32.py` | Function discovery by following control flow from the exidx starts, symbols, relocation targets and BL targets; literal pools and switch tables kept out of the code; one C function per guest function |
| `switchrecomp/runtime/a32.h` | Helpers the generated C uses (shifts with carry, saturation, division, VFP compares and conversions, CRC32) |
| `switchrecomp/runtime/cpu.h` | Adds the AArch32 Q and GE flags to the CPU state |
| `switchrecomp/switchrecomp.py` | Picks the A32 backend for 32-bit games |

Registers use the architectural AArch32-to-AArch64 mapping: r0-r14 are the low halves of x0-x14, and the S/D/Q registers overlay v0-v15. So the runtime's CPU state is shared.

The recompiled C goes into `build/` and is never committed.

## Running it

From the repo root, after `tools/verify_dump.py`:

```powershell
python recompiler\switchrecomp\switchrecomp.py <folder with exefs\ and romfs\> -o Koppile --outdir build\recomp --no-build
```

Not done yet: the runtime side of 32-bit (the 32-bit SVC calling convention, a 32-bit address space and 32-bit IPC pointers) is Milestone 4. There's no A32 fallback interpreter: an address the analysis missed is written to the `.hints` file and the next recompile adds it.
