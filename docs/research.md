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
