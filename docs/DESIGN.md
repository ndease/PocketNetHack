# PocketNetHack design

PocketNetHack is NetHack 5.0.0 on the Analogue Pocket. It follows
PocketAngband's approach and reuses its platform layer: a program on
openfpgaOS, a RAM file system packed into the Pocket's data slots, and a
control system in which each button means what fits the current prompt.

## 1. Platform

openfpgaOS (github.com/openfpgaOS) runs a RISC-V core at 95 MHz with
musl, and gives apps a fixed 320x240 RGB565 screen, buttons and data
slots. Apps are static ELFs built with the SDK's app.ld and of_init.c.
PocketAngband found it the practical route, and nothing NetHack needs
argues otherwise. Facts about the hardware come from the SDK and
Analogue's docs. **Checked on a Pocket** (December 2026): the game
plays, a death leads to a new game, and the idle checkpoint survives
quitting the core. Turn speed and memory use there are not measured yet.

## 2. Architecture

```
NetHack 5.0 core (vendor/nethack, unmodified)
  │  window procs ("pocket")          │  file calls
  ▼                                   ▼
src/win-pocket.c                   src/vfs-redirect.h → src/vfs.c
  screen, contexts, menus,           RAM file system: /lib read-only
  prompts, keyboard                  (game data), /user persistent
  │                                   │
src/gesture.c (buttons → gestures)  src/pocket-main.c (mount, pack,
  │                                   compress, commit)
  ▼                                   ▼
src/hal.h: hal-sdl.c (simulator) or hal-ofos.c (Pocket)
```

**Building NetHack unpatched.** The Makefile takes the list of core
objects from NetHack's own `sys/unix/Makefile.src` (HOBJ). It first
builds `makedefs` for the host (`-DCROSSCOMPILE`) to generate the data
files and `nhlua.h`, then compiles the core for the target with these
flags:

* `SHIM_GRAPHICS`, `DEFAULT_WINDOW_SYS="pocket"`: NetHack's hook for a
  port that supplies its own `shim_procs` window table. Our table is in
  `win-pocket.c`.
* `NOCWD_ASSUMPTIONS`: every file path goes through `gf.fqn_prefix[]`,
  set in `pocket-main.c` to `/lib/` (data, sysconf) or `/user/` (saves,
  levels, lock, scores).
* `SELF_RECOVER`: a game left behind by a power-off is rebuilt from its
  checkpoint on the next start (see §4).
* `ZLIB_COMP`: saves are compressed in-process. Unix builds otherwise
  fork `/usr/bin/compress`.
* `NOMAIL NOSUSPEND NO_SIGNAL NO_FILE_LINKS NOTTYGRAPHICS`: Unix features
  the Pocket doesn't have.

The `UNIX` platform code that we can't use is replaced in
`pocket-sys.c`: lock files, `getlock()` (which recovers without asking),
the random seed, `error()`, and the wizard-mode check (off) and
explore-mode check (on).

Files reach the RAM file system through `-include src/vfs-redirect.h` on
the NetHack sources that touch files (`NH_VFS_SRCS` in the Makefile). It
maps the stdio and POSIX calls (`open`/`read`/`lseek`/`fdopen`/`unlink`/...)
to `vfs_*`. Without DLB, `dlb_fopen` is plain `fopen`. NetHack mixes file
descriptors and `FILE *` on the same file, so `vfs_fdopen` shares the
descriptor's handle, as POSIX does.

## 3. Display

The screen is an 80x29 grid of 4x8 cells (the same 4x8 font as
PocketAngband):

* rows 0–20: the map (NetHack's 80x21);
* rows 21–22: the two status lines, as NetHack writes them (`putstr`).
  The port colours HP (by its share of the maximum), hunger, encumbrance
  and conditions by the words on the line. It doesn't declare
  `WC2_FLUSH_STATUS`: field by field, NetHack runs `status_initialize()`
  at each game start, and `init_blstats()` allows one call per process,
  so the second game in this process (§4, `pocket_exit`) would report
  "Program in disorder" and run without status fields. The player's
  `hilite_status` rules need that route, so they don't apply;
* rows 23–28: the message log (six lines; `--More--` when more arrive
  in one turn);
* the bottom 8 pixels: the hint bar.

Select cycles five map zooms: letters in 4x8, 8x8 and 12x16 cells, then
NetHack's tiles at 8x8 and 16x16 (20x10 grids visible). All but the
first are centred on the hero (`cliparound`). The level is kept in
`/user/zoom`. In letters, detected monsters are inverted and pets get a
green frame; on tiles, detected monsters get a frame and pets a red
heart, as NetHack's tile ports draw them.

**Tiles** are NetHack's own (`win/share/*.txt`, under the NGPL), made at
build time:

* NetHack's `tilemap` (host) writes `tile.c`, the tile number of every
  glyph. NetHack is built with `-DTILES_IN_GLYPHMAP`, so `print_glyph`
  receives that number in `glyphinfo->gm.tileidx`. NetHack reshuffles
  object tiles to match their randomised descriptions at each new game
  and restore, in place, so `pocket-main.c` puts back `tile.c`'s numbers
  before each game. Tile numbers aren't saved, so saves are unchanged.
* `tools/tiledump.c` (host) reads the tile files with NetHack's
  `tiletext.c`, in `tile2bmp`'s order: monsters, objects, other, then
  the monsters again in grey for statues.
* `tools/mktiles.py` packs them as one 29-colour palette and a byte per
  pixel (`/lib/tiles`, 590 KB). The tiles' background colour is drawn
  black.
* At the first tile zoom, the port expands them to RGB565 at 16x16 and,
  averaging 2x2 blocks, at 8x8 (1.5 MB of heap). Drawing a tile is a
  row-by-row copy. Menus and
text windows cover the screen, with a title bar and page count. Yes/no
choices are drawn after their question on the last log line. The
on-screen keyboard is a 13x5 grid.

## 4. Storage and saving

The game data (NetHack's `dat` files, Lua level scripts, sysconf) is
packed into `pocketnethack.pak` (about 2.1 MB, with the tiles) and mounted read-only at
`/lib`. The save slot (256 KB) holds the persistent `/user` tree.
A level is about 30 KB in the checkpoint, about 2 KB once the whole
`/user` image is compressed. Measured in the simulator (a temporary hook
calling `goto_level()` on every level of every branch but the Planes,
with a checkpoint after each): the save grows from 9 KB on level 1 to
157 KB with all 70 levels. The Quest's levels weren't reached that way;
they would add a few KB. Entering the Planes deletes every earlier level
(`goto_level`, `cant_go_back`), so that is the peak. Real games add
dropped items, monsters and dug rock, which this didn't. A save over the
limit is refused (by both HALs, `HAL_SAVE_MAX`), and the port warns the
player once; the previous save stays on the card. Spreading `/user` over
a second save slot would lift the limit (roadmap).

* **Save and quit** writes NetHack's normal save file, which zlib
  compresses: 14 KB on the first level.
* **Checkpoint**: NetHack's `save_currentstate()` writes the current
  level and the game state (its INSURANCE option). NetHack calls it on
  every level change; the port also calls it after 5 s without input at
  the command prompt. Whenever NetHack waits for a key and `/user` has
  changed, `wait_key()` commits it, so a level change reaches the card
  straight away (checked: a kill 2 s after leaving the tutorial resumed
  on the new level).
* **Recovery**: on the next start, `getlock()` finds the lock file and
  runs `recover_savefile()`. That rebuilds a normal save from the level
  files, which then restores.
* The checkpoint keeps every visited level as its own uncompressed file
  (20–45 KB each). So `pocket_persist()` compresses the whole `/user`
  image with zlib: it is stored as a one-file archive containing
  `user.z`, 13 KB for a new game. The HAL still sees an ordinary `.pak`
  whose header gives its length. An uncompressed image (written by
  earlier builds) still loads.
* `/user/lastname` keeps the character's name, so later starts skip the
  name prompt and resume.
* `/user/.nethackrc` holds the player's options: `HOME` is set to `/user`
  so NetHack reads it at each start, and `#saveoptions` writes it. After
  the first new game the port appends `OPTIONS=!tutorial` (unless the
  file already sets the tutorial option), so the tutorial is offered
  once per card.
* `record`, `logfile` and `xlogfile` (the high scores and game logs) are
  created empty in `/user` at the first start, as Unix NetHack's install
  does; NetHack only appends to them. Their `fcntl()` record locks go to
  `vfs_fcntl()`, which grants them (one program, one game).

**Game over.** NetHack ends a finished game with `exit()` from
`nh_terminate()`, and on the Pocket an app that exits drops to the
openfpgaOS screen (the SDK's `of_relaunch()` is not supported there).
`end.c` is compiled with `-Dexit=pocket_exit`: when
`program_state.gameover` is set (death, quit, escape, ascension),
`pocket_exit()` waits for A, commits `/user` and `longjmp()`s back into
`main()`, which runs the start-up sequence again. NetHack 5.0 supports
this: `early_init()` resets all its globals, and with `FREE_ALL_MEMORY`
`nh_terminate()` has freed the finished game. The window port's
`init_nhwindows()` drops the old game's windows and screen. Any other
exit (after Save and quit) really exits.

## 5. Controls

`gesture.c` turns button events into gestures: taps, holds, directions
(with diagonals from two directions pressed together) and
modifier+button chords. Each context configures which buttons are
modifiers and which have hold actions. The contexts come straight from
NetHack's window procs and `program_state.input_state`:

| Context | From | Buttons |
|---|---|---|
| command | `nh_poskey` at `commandInp` | moves, smart A, actions menu, L layer |
| position | `getposInp` | cursor, monster/object cycling |
| direction | `getdirInp` | eight directions, self, up/down |
| choice | `yn_function` with known answers | answer strip |
| item | `yn_function` for an object (`[abc or ?*]`) | list, all, keyboard |
| menu | `select_menu` | pick one/any, pages |
| text | `getlin`, `askname` | on-screen keyboard |
| more | log overflow | continue |

When the prompt gives no list of answers (`resp == NULL`), they are
taken from the `[...]` in the prompt. Select in any prompt opens the
keyboard to send a single key, so every NetHack command stays reachable.
The full table is in [CONTROLS.md](CONTROLS.md).

## 6. Licensing

NetHack is under the NetHack General Public License only. Its paragraph
2b requires a work containing NetHack to be licensed on identical terms,
so this project's own code is NGPL (LICENSE, LICENSE-NGPL).

* Lua (MIT) and zlib (zlib licence) are permissive and combine freely.
* The tiles are NetHack's own, from its source tree, under the NGPL
  like the rest of NetHack.
* The openfpgaOS build also links the SDK's start-up code and headers
  (Apache-2.0) and musl (MIT). The NGPL, unlike GPL v2, doesn't define
  how it treats system libraries. We treat these as the platform's
  runtime library: they are not NetHack or derived from it, and NetHack
  ports have always linked their platform's C runtime under its own
  terms. The bitstream, loader and kernel run the game but are not
  linked with it.
* Paragraph 3 requires the source to go with binaries, or for
  non-commercial distribution, information on how to get it. The SD card
  carries every licence plus `SOURCE.txt`, which points to this
  repository and its pinned submodules.

This is a reading of the licences, not legal advice.

## 7. Roadmap

Known NetHack 5.0.0 bug (also in its development code, December 2026):
the count of Lua callbacks (`nhcb_counts`) is not saved, so leaving the
tutorial in a resumed game reports "nh.callback counts are wrong /
Program in disorder" once. Play continues; we keep NetHack unpatched.

1. **Measure on the Pocket**: turn speed on busy levels (Lua level
   generation and vision are the likely costs), heap use, and save size
   over a long game. PocketAngband needed LTO and `-DNDEBUG`, which the
   build already uses.
2. **Tutorial**: check that its text-heavy messages read well on the
   Pocket's screen.
3. **Quick menu**: done as a "Right now" section on top of the X menu
   (`situational_actions()` in win-pocket.c). Unlike PocketAngband it
   suggests actions, never items: most NetHack items are unidentified,
   so the port can't tell a healing potion from a harmful one. The
   location actions follow NetHack's own `herecmdmenu`.
4. **Tiles**: done, NetHack's own (§3), and checked on the Pocket.
5. **Library image and core icon**: done. `tools/mkimages.py` draws
   them for `make ofos`, in the format PocketAngband's tool found: the
   title "NetHack" in the port's 6x8 font at 8x, over a faint dungeon
   map in the same font (`Platforms/_images/nethack.bin`, 521x165), and
   a shield with an `@` cut out of it (`icon.bin`, 36x36, an 18x18 grid
   at 2x2). Checked on the Pocket.
6. **Options menu** (`O`) usability with the Pocket's buttons.
7. **Jump to a menu item by its letter**, without the keyboard.
8. **Saves over 256 KB**: measure the save in a real deep game; if it
   comes near the limit, spread it over two of the core's save slots
   (§4).
