# Sending Koppile's achievements to RecompLauncher

RecompLauncher hosts the list; the game doesn't load it from this repo. This is what to send them and how. (Nothing
has been sent: this is for you to do.)

## How

- The form: https://recomplauncher.com/submit?platform=pc (once your recomp is claimed in their developer hub,
  https://recompstore.com/hub, you can also edit the list yourself under PC recomps, Achievements), or
- their Discord (linked from recomplauncher.com), saying the list is ready for review.

## What

1. **The list:** `docs/achievements/koppile.json` (28 achievements, 560 points, events list, `"game": "koppile"`,
   `"versions": ">=0.1.0"`). Our own titles and descriptions; no game text or art.
2. **The build:** KoppileSetup.exe from `python tools\make_package.py --nstool <nstool.exe>`. After the player's
   Build, the game folder has `koppile_engine.exe`; RecompLauncher starts that exe directly, with no arguments. It
   finds its game files, `Koppile.ini` and the save next to itself, from any working folder.
3. **Which copy:** update 1.1.3 only. SHA-1s from your dump:

   | File | Size | SHA-1 |
   | --- | --- | --- |
   | `exefs/main` of 1.1.3 (in the list's `copies`) | 13,159,175 | `a205feb386225b375dd07f91be3613b36cc7f3ac` |
   | `Pikmin 3 Deluxe v1.1.3.nsp` (update) | 26,772,759 | `410f61345405e61cbb55bd30e349ffb2da073ee7` |
   | `Pikmin 3 Deluxe [0100f4c009322000] [v0].nsp` (base) | 6,979,885,840 | `16f334951119d3e3ea88a27c8791d88f1d71d49e` |

   Title ID 0100F4C009322000, update title version 262144. NSP files can differ between consoles (their tickets), so
   `exefs/main` is the one that is the same for every player.

## Questions to ask them

- How Easy Setup identifies a Switch game for `copies` (their console list has no `switch` yet; the list leaves
  `console` out). Swap in what they want.
- Whether they want leaderboards (none yet) or rich presence lines in another form (the game sends
  `Story: the river, day 12`, `Mission: treasure 3`, `Bingo battle`).

## Check before sending (needs play, see HOOKS.md "Verified")

- A mission result in the log (`[ach] report …` with `m_Clear` and `m_GetMedal`): if gold and platinum aren't 3 and 4,
  change the two `mission_medal_<n>` events in the list.
- That Story mode has 66 kinds of fruit (`fruit_all`).
- A boss fight: `[ach] event beat_boss_<n>` must appear when the boss falls, not when its arena loads.
