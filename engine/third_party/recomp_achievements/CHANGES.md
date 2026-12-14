# Recomp Achievements in Koppile

- Upstream: https://github.com/elripalda/RecompAchievements, commit `3b95f14d195a56e24cc12608d52b408398bd561a`
  (2026-12-11). License: the Recomp Achievements License 1.0 (`LICENSE`); rcheevos and cJSON keep their MIT
  licenses in `sdk/third_party/`.
- Copied unmodified: `LICENSE`, `README.md`, `docs/SPEC.md`, `docs/adding-it.md` and `sdk/` (CMakeLists.txt, include,
  src, third_party, tests). Not copied: `sdk/bridges/`, `samples/`, `examples/`, `docs/retroachievements.md`.
- Changes: none. Koppile builds it with `add_subdirectory` from `engine/CMakeLists.txt` (RetroAchievements off).
