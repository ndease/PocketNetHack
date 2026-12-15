# PocketNetHack controls

The Pocket has a D-pad, A B X Y, L R, Start and Select. What each button
does depends on what NetHack is asking for. The **hint bar** at the bottom
of the screen always shows the current meanings. Two rules hold
everywhere: **A** does it, **B** backs out.

## On the map

| Button | Action |
|---|---|
| D-pad | Move (and fight). Diagonals: press two directions together. |
| **A** | Smart action: **Descend**/**Ascend** on stairs or a ladder, **Pick up** where there are objects, otherwise **Search**. The hint bar names it. It never takes the up stairs out of the dungeon on level 1 (that ends the game) unless you carry the Amulet; `<` from the command list still can. |
| B + D-pad | Rush in that direction (`Shift`+direction) |
| **X** | Actions menu. When something calls for it, a **Right now** section comes first: Pray and Engrave (for Elbereth) when your HP is low, Pray when weak from hunger, Eat when hungry, Drop several when burdened, Pay with unpaid items, and the actions for a fountain, sink, throne, altar or container where you stand. Then all actions, always in the same order: eat, quaff, read, zap, cast, apply, wear, take off, wield, put on, remove, throw, open, close, kick, pray, rest, look here, drop, drop several, swap weapons, engrave, discoveries, character overview, save and quit |
| **Y** | Inventory (`i`) |
| R | Fire from the quiver (`f`) |
| hold R | Look at a map position (`;`) |
| L | Look here (`:`) |
| Start | Extended command list (`#`): every command NetHack has |
| Select | Map zoom: letters at 4x8 (the whole map), 8x8 and 12x16, then NetHack's pictures (tiles) at 8x8 and 16x16. All but the first keep you centred, and the zoom is remembered next time. On tiles, a red heart marks a pet. |
| hold Select | Message history (`^P`) |

**Second layer: hold L**

| Button | Action |
|---|---|
| L + D-pad | Fight in that direction (`F`), even what you can't see |
| L + A | Pick up (`,`) |
| L + B | Drop (`d`) |
| L + X | **Travel** (`_`): pick a spot and walk there by the shortest known way. Start jumps the cursor to the down stairs. |
| L + Y | Equipment in use (`*`) |
| L + R | Repeat the last command (`^A`) |

## Choosing a map position (looking, travelling, targeting)

| Button | Action |
|---|---|
| D-pad | Move the cursor; B + D-pad moves it 8 squares |
| A | Pick this position |
| R / L | Next / previous monster |
| X | Next object |
| Y | Back to yourself |
| Start | Jump to the down stairs (`>`), when you have seen them |
| B | Cancel |
| Select | Type any key NetHack accepts here |

## Choosing a direction

D-pad for the eight directions, **A** for yourself (`.`), **X** up (`<`),
**Y** down (`>`), **B** cancel.

## Choosing an item ("What do you want to eat? [fgh or ?*]")

**A** lists the suggested items (`?`), **X** lists everything (`*`),
**B** cancels, and **Select** opens the keyboard to type an item letter.

## Yes/no and other choices

The answers appear after the question. **Left/right** move between them,
**A** answers, **B** cancels (as Escape: usually "no" or "quit"), and
**Select** types any key.

## Menus

**Up/down** move, **left/right** or **L/R** turn pages. In a menu where you pick one thing,
**A** picks it. Where you pick several, **A** marks or unmarks the line,
**X** marks everything (or clears it all if everything is marked), and
**Start** confirms. **B** cancels. Text pages
(help, the opening story) scroll with the D-pad, and **A** turns the page.

## --More--

When more messages arrive than the log shows at once, the game waits
for **A** (or B or Start) before showing the rest.

## Typing text (names, wishes, engravings)

An on-screen keyboard: **D-pad** moves, **A** types the letter, **X**
types a space, **B** deletes (or cancels when the line is empty), **L/R**
shift, **Start** finishes.

## When a game ends

After you die (or quit, escape or ascend), NetHack's end-of-game
questions and the high-score list appear; **B** on the first question
skips the rest. Then **A** starts a new game: the name keyboard opens with
your last name filled in, so Start keeps it.

## Saving

**X → Save and quit** saves and ends the session; the next start goes
straight back to the game. You can also just switch the Pocket off when
you are on the map. The game keeps a checkpoint on every change of level
and after 5 seconds without input, and the next start rebuilds the game
from it, losing at most the moves since then.

The Pocket keeps at most 256 KB of save. A whole dungeon measured about
160 KB, so a full game should fit. If one ever outgrows it, a warning
says so: the game goes on, but isn't saved any more.

## The status line

HP turns yellow below two thirds, orange below a third, and red when it
is dangerously low. Hunger and burden are yellow, orange or red by
severity. Conditions are coloured by danger: deadly ones (Stone, Slime,
Strngl, FoodPois, TermIll) red, Stun, Conf, Blind and Deaf yellow,
Hallu magenta, and Lev, Fly and Ride cyan. NetHack's own
`hilite_status` option has no effect on the Pocket.

## Options and the tutorial

NetHack offers its tutorial at the first new game on the card only. Your
options are read from a settings file kept with your save. To keep
changes made in the `O` menu, run **Start → saveoptions** (NetHack calls
this command experimental).
