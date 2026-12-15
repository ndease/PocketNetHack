# PocketNetHack

[NetHack](https://www.nethack.org) 5.0 for the **Analogue Pocket**, with a
control system designed for a handheld's twelve buttons. It runs as a
program on [openfpgaOS](https://github.com/openfpgaOS), at 320x240. It is
built the same way as [PocketAngband](https://github.com/ndease/PocketAngband)
and shares its platform layer.

## The controls in one paragraph

Buttons mean what makes sense for what the game is asking: a command, a
map position, a direction, an item, yes/no, text or a menu. **A** always
does it, **B** always backs out, and the **hint bar** at the bottom always
shows the current meaning of every button. On the map, **A** is a *smart
action* (go down or up stairs, pick up, else search). **X** opens a menu
of common actions, topped by what the situation calls for (pray when HP
is low, eat when hungry, the actions for a fountain or altar you stand
on), **Y** the inventory, and **Start** every extended
command, so nothing is ever out of reach. **L** is a shift key for a
second layer. **Select** cycles the map zoom, from letters to NetHack's
own tiles, and in any prompt it opens an on-screen keyboard to type a key
directly. The full reference is in
[docs/CONTROLS.md](docs/CONTROLS.md).

## Status

* ✅ **Runs on the Pocket** (December 2026): playable. A death leads to
  the end-of-game screens and a new game, and quitting the core then
  starting it again resumes from the idle checkpoint.
* ✅ Plays in the **desktop simulator** (SDL2, macOS/Linux): character
  creation, the tutorial, the map in letters or tiles at five zoom
  levels, menus, prompts, targeting, travel, a coloured status line, and
  saving.
* ✅ Saves: Save and quit, plus a checkpoint on every level change and
  after 5 seconds idle at the map. After a power-off the game recovers
  from the checkpoint on the next start, without asking. The save is
  zlib-compressed (11 KB after two levels).
* ✅ `make ofos` builds a complete SD card tree for the Pocket, and
  `make release` a zip of it.
* Not yet measured on the Pocket: turn speed on busy levels, and memory
  over a long game. What comes next is in
  [docs/DESIGN.md §7](docs/DESIGN.md#7-roadmap).

### The save limit

The Pocket's save slot holds 256 KB, and every level visited stays in
the save until you enter the Elemental Planes, when NetHack drops them.
Measured in the simulator, a save with every level of every branch
(about 70, freshly made) is 157 KB, about 2 KB a level, plus a few KB
for the Quest. That leaves about 90 KB for what a long game adds: items
left lying around, dug tunnels, a full inventory. A full game should
fit, but that isn't proven by playing one. If a save ever doesn't fit,
the game says so on screen. It goes on, but nothing more is saved, so
progress since the last save is lost when the Pocket is switched off.

## Build and run the simulator

```bash
git submodule update --init
```

```bash
git -C vendor/nethack submodule update --init submodules/lua
```

```bash
brew install sdl2
```

```bash
make run
```

The first start asks for a name; later starts go straight back to that
character's game. The save is kept in `run/save.pak`. `make` also packs
NetHack's data into `build/game.pak`. These two files stand in for the
Pocket's data slots. To look inside a save, run
`python3 tools/mkpak.py list run/save.pak` (the game files are inside
`user.z`, compressed).

Keyboard (any SDL game controller also works, mapped by button position):

| Pocket | Keyboard |
|---|---|
| D-pad | Arrow keys |
| A / B | X / Z |
| X / Y | S / A |
| L / R | Q / W |
| Start / Select | Enter / Right Shift (or Backspace) |
| *(simulator only)* screenshot / quit | F12 / Escape |

## Tests

```bash
make test
```

**Scripted runs** drive the simulator with button input, for repeatable UI
checks:

```bash
POCKET_SCRIPT=demo.txt POCKET_HEADLESS=1 ./pocketnethack
```

The script format has one step per line:

* `a 80`, `l,up 120`, `none 500`: hold those buttons for that many ms
* `shot file.bmp`: save a screenshot
* `quit`: end the run
* `#`: a comment

Other variables: `POCKET_DATA` (game data archive, default
`build/game.pak`), `POCKET_SAVE` (save image, default `run/save.pak`) and
`POCKET_LOG=1` (echo the game's messages to stderr) and
`POCKET_SAVE_MAX` (a lower save size limit in bytes, to see what happens
when a save outgrows the Pocket's 256 KB slot).

## Building for the Pocket

This needs the xPack RISC-V toolchain and a clone of the openfpgaOS SDK,
which provides the C library (musl), the linker script and the prebuilt
core (bitstream, loader and kernel). If PocketAngband is checked out
beside this repository, its `toolchain/` can be linked instead.

Download `xpack-riscv-none-elf-gcc-*-darwin-arm64.tar.gz` (or the
linux-x64 archive) from
[xpack-dev-tools/riscv-none-elf-gcc-xpack](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases)
and unpack it into `toolchain/`, which git ignores. Then link it and clone
the SDK:

```bash
ln -sfn xpack-riscv-none-elf-gcc-15.2.0-1 toolchain/riscv
```

```bash
git clone --depth 1 https://github.com/openfpgaOS/openfpgaSDK.git toolchain/openfpgaSDK
```

```bash
make ofos
```

This writes `build/ofos-sd/`, laid out like the SD card. Copy its three
folders onto the card's root, merging with what is there:

```
Cores/ndease.nethack/                core JSON (from the SDK's templates),
                                     os25.rbf_r bitstream, loader.bin
Assets/nethack/common/               os.bin (kernel), pocketnethack.elf,
                                     pocketnethack.pak (game data),
                                     licenses/ (all licence notices)
Assets/nethack/ndease.nethack/NetHack.json   which file goes in which slot
Cores/ndease.nethack/icon.bin        the core's icon (a shield)
Platforms/nethack.json
Platforms/_images/nethack.bin        the library image (the title)
```

The save goes to the core's first save slot (`pocketnethack.sav`, at most
256 KB). `make release` lays the tree out from scratch and zips it as
`build/PocketNetHack-0.1.0.zip` (set `OF_VERSION` to change the version),
with a `.sha256` file beside it.

## Layout

```
src/win-pocket.c     NetHack window port: screen, contexts, controls,
                     menus, prompts, on-screen keyboard
src/pocket-sys.c     NetHack's platform functions (lock files, recovery)
src/pocket-main.c    entry point, storage, compressed save commit
src/gesture.[ch]     button gesture recogniser (pure C, tested)
src/vfs.[ch]         RAM file system NetHack runs on (tested)
src/vfs-redirect.h   points NetHack's file calls at the RAM file system
src/hal.h            hardware abstraction
src/hal-sdl.c        desktop simulator
src/hal-ofos.c       the Analogue Pocket, on openfpgaOS
src/script.[ch]      scripted button input (simulator)
src/fonts/           our fonts (tools/mkfont4x8.py, tools/mkfont6x8.py)
pkg/lib/sysconf      NetHack's system configuration for the Pocket
pkg/openfpgaos/      the openfpgaOS instance: data slots
tools/mkpak.py       builds, lists and unpacks .pak archives
tools/mkrelease.py   packs the SD card tree into a release zip
tools/runtime-provenance.py  records the shipped openfpgaOS runtime
vendor/nethack/      NetHack 5.0.0, git submodule, unmodified
vendor/zlib/         zlib 1.3.2, git submodule, unmodified
```

## License

The NetHack General Public License, like NetHack itself: free to copy,
change and share, with source available to everyone you give it to. The
Pocket build also contains the openfpgaOS SDK's runtime (Apache-2.0),
musl (MIT), Lua (MIT) and zlib, under their own terms. `make ofos` puts
all the licence notices on the SD card, in
`Assets/nethack/common/licenses/`. See [LICENSE](LICENSE) and
[docs/DESIGN.md §6](docs/DESIGN.md#6-licensing).
