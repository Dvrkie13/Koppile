# Confirmed findings

Facts checked against a real dump, so later sessions don't re-investigate. Only facts here: no game code or data.

## Target version: update 1.1.3

| Item | Value |
| --- | --- |
| Title ID (base) | `0100F4C009322000`, Application, version 0 |
| Update title ID | `0100F4C009322800` (patch) |
| Update title version | 262144 (`0x40000`, "v4") |
| Display version (control.nacp) | `1.1.3` |
| Update key generation | 11 |
| Update ticket | yes (titlekey crypto); the base NSP has no ticket |

The update's program NCA holds a complete exefs (not a delta), so the 1.1.3 `main` comes from the update alone. The romfs in the update is a patch over the base game's romfs and needs the base program NCA to merge (`nstool --basenca`).

## Merged romfs (base + 1.1.3)

- 3413 files, 6.47 GB. Top-level folders are per region/language (`USEng`, `EUEng`, `JPJpn`, ...) plus the shared `CMCmn`.
- Partition `/1` of the update's program NCA, merged with `--basenca` (the base program NCA's romfs is its section 1).
- nstool 1.9.2 checks every block of the merged romfs against the update's hash tree while extracting (`HierarchicalIntegrityStream`). Tested: 3 flipped bytes in the base NCA's romfs made it fail with "Data layer block(s) failed hash validation". So a merge that succeeds proves the base data, because the update itself is checked against its metadata hashes.

## Dump quirks

- A base NSP may have no ticket while its program NCA still uses titlekey crypto (rights ID `0100F4C009322000000000000000000B`). nstool then takes the title key from `title.keys` next to `prod.keys`.
- A base program NCA can differ from the SHA-256 in the base metadata (seen with a real dump) while its romfs still passes the update's hash tree. The difference is presumably in the header, made by the dumper; it doesn't matter, because Koppile takes exefs from the update and romfs through the update's hash tree.
- nstool 1.9.2 prints `NCA Header Main Signature: FAIL` and `ACID Signature: FAIL` even for a pristine update NCA whose SHA-256 matches its metadata, so those warnings say nothing about a dump's integrity.

## The game is 32-bit ARM, not ARM64

- `main.npdm` flags byte (offset 0x0C) is `0x04`: the 64-bit-instruction bit is off, address space type 2 (32-bit).
- Instruction statistics over `.text` (1.1.3): `main` 4,455,752 words, 84.9% with the A32 "always" condition, 16,743 `bx lr`, 49,783 `push {...}`, 0 AArch64 `ret`, 0 AArch64 `stp x29, x30`. `sdk`, `subsdk0` and `rtld` look the same (81-87% A32 AL).
- So the code is AArch32, mostly A32 (whether there is any Thumb code hasn't been checked). The 64-bit flag is consistent with a Wii U port.
- SwitchRECOMP v190 (commit `713c861`) translates AArch64 only. Its `nxloader.parse_npdm` reads `is64` but nothing uses it. Run on this exefs, its analysis finds 4 functions / 5 instructions, and its MOD0/dynamic parsing finds no symbols, relocations or imports (it expects 64-bit ELF structures).

## 32-bit module layout (for the recompiler)

- MOD0 sits at offset 8 in `main`, `sdk` and `subsdk0`, and at 0x2018 in `rtld`. Its dynamic section is Elf32 (8-byte entries), symbols are 16 bytes, relocations are REL (`DT_REL`=17, `DT_PLTREL`=17), with `R_ARM_RELATIVE` = 23 keeping its addend in the patched word.
- MOD0's two "eh_frame_hdr" offsets point at `.ARM.exidx` instead: 8-byte entries, the first word a prel31 offset to a function start. Entry counts: `main` 55,158, `sdk` 17,159, `subsdk0` 7,584, `rtld` 22. No entry is odd, so there is **no Thumb code**.
- Relocation targets inside `.text`: `main` 55,929 (vtables and callbacks). Symbols: `sdk` 24,407, `subsdk0` 10,362, `main` 26.
- `switch` statements compile to `cmp rC,#N / bhi / adr rA,T / ldr rB,[rA,rC,lsl #2] / add pc,rA,rB`, with T (N+1 offsets relative to T) right after the `add`: 1,175 of them across the four modules. Calls into other modules go through classic ARM PLT stubs (`add ip,pc,#0,12 / add ip,ip,#n,20 / ldr pc,[ip,#m]!`, padded with `D4D4D4D4`).
- Reached code: 120,814 functions, 6,338,594 instructions, 345,485 literal-pool and table words. With the current translator 321 instructions are unsupported (0.005%), almost all uncommon NEON in `sdk`.

## 1.1.3 exefs

| File | SHA-256 |
| --- | --- |
| `main` | `4a64f1cad8ddfa8892f4e904041ccbdc48a163a9225eb8b22df7810b9ea208ea` |
| `main.npdm` | `d2f7d0a916562c21cc08aecfedcffea45bc9eae7d71f747b61cd65772b2c6445` |
| `rtld` | `65d1b519008193abbdc8ce26c9196af647770c38aa23f7cebe76451cc1e942a2` |
| `sdk` | `74795d743e18b0f4bff4fa1c4231e832d4e3662c9d030c5ef06383aeeb4dd437` |
| `subsdk0` | `9905a0a3dd55d9b8a3943e89343cf32736ec49711b80b42daee9cb5603a9e422` |

There is only one `subsdk` (`subsdk0`).

### `main` (NSO)

- Build ID (ModuleId): `d467f5ad367bbee88c51f8c468143cf23486a44b`
- `.text`: offset `0x0`, size `0x10ff520`
- `.rodata`: offset `0x1100000`, size `0x484070`
- `.data`: offset `0x1585000`, size `0x1d8aec`
- `.bss`: size `0x75a514`
