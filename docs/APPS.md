# Installable apps (.bda)

A BlackDeck app is **a single text file** with the `.bda` extension ("BlackDeck app").
The firmware compiles it to bytecode and runs it in a small virtual machine:
no toolchain, no PC. You can write and edit apps directly on the
device with the editor, so the language uses keywords instead of
symbols (few hard-to-reach keys on the tiny keyboard).

- [Installing an app](#installing-an-app)
- [Your first app, step by step](#your-first-app-step-by-step)
- [The language](#the-language)
- [Screen, console and pixels](#screen-console-and-pixels)
- [Available functions](#available-functions)
- [Constants](#constants)
- [Errors, interruption and limits](#errors-interruption-and-limits)
- [Example apps](#example-apps)

## Installing an app

Apps live in two folders: `/sd/apps` (SD card) and `/int/apps` (internal storage).

1. **From a PC**: copy the `.bda` file into the `apps` folder on the SD card.
   Find examples in `flavours/<name>/app/<app>/<app>.bda` or extract the selected board’s `apps.zip` from the web installer.
2. **From the device**: open any `.bda` in FILES and choose *Install app*.
3. **By writing it on the device**: in APPS press `n`, give it a name, and the editor
   opens on a template that already works.

Installed apps show up in two places:

- on the **home screen**, alongside the system apps: type the name and press enter;
- in **APPS**, the manager: `enter` runs, `m` opens the menu (Run, Info, Edit source,
  Copy to internal / SD card, Delete, New app, How to install), `n` creates a new
  app, `?` shows the help.

### Header

The first comment lines describe the app (all optional):

```
# name: Dice
# desc: Dice and coin flip
# author: BlackDeck
# version: 1.0
```

`name` is the title shown in the bar and in the manager (without it, the file
name is used); `desc` is the short description in the list (20-28 characters recommended).
The header ends at the first line that is not a comment.

## Your first app, step by step

1. Open APPS, press `n`, type `tables`, enter. The editor opens.
2. Replace the contents with:

   ```
   # name: Times Tables
   # desc: Practice your times tables

   points = 0
   for turn = 1 to 5
     a = rnd(9) + 1
     b = rnd(9) + 1
     r = num(input("What is " + a + " x " + b + "? "))
     if r == a * b then
       color(2)
       print("  correct!")
       points += 1
     else
       color(1)
       print("  no, it's ", a * b)
     end
     color(0)
   end
   print()
   print("Score: ", points, " out of 5")
   ```

3. Save and leave the editor: the app is already in the list. Enter to try it.
4. If there is an error, a box tells you the **line and the reason** (`line 9: expected ')' ...`):
   `m` > *Edit source*, fix it, try again.

When the program reaches the end after having written something, the firmware waits
for a key ("program ended") so the result stays readable. `exit()` quits immediately.

## The language

One statement per line. `#` starts a comment. Upper and lower case are distinct.
Multiple statements on the same line are separated with `;`. Inside `( )` and `[ ]` you can
break lines freely.

### Values

| type     | examples                       | notes |
|----------|--------------------------------|------|
| number   | `42`  `-7`  `0xFF`  `'q'`      | signed 32-bit integers; **no decimals**. `'q'` is the character code (113). On overflow the value wraps around (2147483647 + 1 = -2147483648) |
| string   | `"hello"`  `"a\nb"`            | immutable. Escapes: `\n` `\t` `\"` `\\` |
| array    | `[1, 2, "three"]`  `[]`        | grows with `push`; can hold any value, including other arrays |
| `nil`    | `nil`                          | "no value": returned by a function without `return`, by `num("abc")`, by `load` of a file that does not exist |

`true` and `false` are 1 and 0. **False** = `0` or `nil`; everything else is true
(including `""`).

### Variables

```
x = 10              # global: visible everywhere, including inside functions
x += 1              # also -=  *=  /=  %=
local t = x * 2     # local: only inside the function (or the main block)
```

A variable is **global** unless declared with `local`. The parameters of a
function and the variable of a `for` inside a function are local. Reading a
variable that was never assigned is an error (`variable 'x' is not set`): this way typos are
caught right away.

### Operators (from lowest to highest precedence)

| operators                  | meaning |
|----------------------------|-------------|
| `or`                       | true if either one is; returns the first true value |
| `and`                      | true if both are; does not evaluate the second if the first is false |
| `not`                      | negation: `not a == b` means `not (a == b)` |
| `==  !=  <  <=  >  >=`     | comparison, result 1 or 0. `<` and the like: between numbers or between strings |
| `+  -`                     | addition, subtraction; `+` with a string **concatenates** (`"n=" + 5` → `"n=5"`) |
| `*  /  %`                  | multiplication, integer division (truncates toward zero), remainder |
| `-x`                       | sign change |
| `a[i]`                     | element of an array, or code of character `i` of a string (counting from 0) |

`=` assigns, `==` compares. Dividing by zero stops the program with an error.

### Control flow

```
if x > 10 then
  print("big")
elif x > 5 then
  print("medium")
else
  print("small")
end

while x > 0
  x -= 1
  if x == 3 then continue end       # skips to the next iteration
  if x == 1 then break end          # leaves the loop
end

for i = 1 to 10 do print(i) end     # 1, 2, ... 10
for i = 10 to 0 step -2             # 10, 8, ... 0
  print(i)
end
```

`then` and `do` are optional when followed by a line break; they are needed to write everything on
one line (`if k == 'q' then break end`). Every `if`, `while`, `for`, `fn` is closed
with `end`. The limit and step of a `for` are computed only once, at the start.

### Functions

```
fn mean(a, b)
  return (a + b) / 2
end

print(mean(4, 10))                 # 7
```

Functions can only be defined at the top level (not inside other blocks),
anywhere in the file: they can be called even before their definition.
Recursion is allowed (up to 128 nested calls). `return` without a value
returns `nil`; at the top level it ends the program.

Variable names and function names do not clash: `len = len(s)` is
valid. You cannot, however, define a function with the name of a built-in
function, nor assign to a constant (`W = 5` is an error).

Reserved words: `fn end if then elif else while do for to step break continue
return local and or not nil true false`.

## Screen, console and pixels

An app starts in **windowed mode**: title bar at the top, hint
line at the bottom, and the app area in between. Two things share that area:

- the **text console** (`print`, `write`, `at`, `cls`, `color`, `input`): a
  grid of `COLS` x `ROWS` characters that scrolls by itself when it is full;
- the **pixels** (`rect`, `pix`, `line`, `circle`, `text`...): coordinates from `(0,0)`
  at the top left of the area to `(W-1, H-1)`. Whatever falls outside the area
  is clipped, never an error.

`screen(1)` switches to **full screen** (no bars, 320×240 on T-Deck or 1280×720 on Tab5).
`screen(0)` goes back to the window. `H` and `ROWS` change accordingly.

The user can choose between two fonts, so **do not take the sizes for granted**:

| font  | `COLS` | `ROWS` window / full     | `FW`x`FH` | `H` window / full     |
|-------|--------|--------------------------|-----------|-----------------------|
| T-Deck 6x12  | 53     | 18 / 20                  | 6 x 12    | 216 / 240             |
| T-Deck 8x16  | 40     | 13 / 15                  | 8 x 16    | 208 / 240             |
| Tab5 12x24 | 106 | 28 / 30 | 12 x 24 | 672 / 720 |
| Tab5 16x32 | 80  | 20 / 22 | 16 x 32 | 656 / 720 |

Use `W`, `H`, `COLS`, `ROWS`, `FW`, `FH` to compute positions, and the theme
colors (`FG`, `BG`, `DIM`, `HI`) so the app is readable with every theme.

The screen is updated when the app **waits**: `key`, `inkey`, `sleep`,
`input`. An animation is therefore: draw, `sleep(30)`, repeat.

## Available functions

### Text console

| function            | what it does |
|---------------------|---------|
| `print(a, b, ...)`  | writes the values one after another (with no spaces in between) and starts a new line |
| `write(a, b, ...)`  | like `print` but without starting a new line |
| `cls()`             | clears the app area and moves the cursor to the top left |
| `at(col, row)`      | moves the cursor (from 0; values outside the grid are clamped) |
| `color(n)`          | text style: 0 normal, 1 dim, 2 highlighted, 3 inverse, 4 inverse highlighted, 5 inverse dim |
| `input(prompt)`     | asks for a line of text (max 100 characters) and returns it as a string; `nil` if the user cancels using Back. The prompt is optional |

### Keys and touch

| function   | what it does |
|------------|---------|
| `key()`    | waits for a key and returns its code |
| `inkey()`  | does not wait: code of the key pressed, or 0 |
| `tx()` `ty()` | coordinates of the last touch (after `key`/`inkey` has returned `TOUCH`), in the same coordinates as the pixels |

The code is the character's code (`'a'`, `'7'`, `' '`) or a constant:
`UP DOWN LEFT RIGHT` (trackball), `OK` (trackball click), `ENTER`, `BKSP`,
`TAB`, `ESC` (trackball held down: by convention "back"), `TOUCH`.
On Tab5 the on-screen keyboard sends the same events to `key()`, `inkey()` and `input()` as the A164. Taps on its buttons never reach the script as `TOUCH`. Use Move to uncover part of a full-screen app. Quit interrupts the script, while Esc delivers `ESC`.

On Tab5 the arrows return the direction keys, Ctrl+Enter returns `OK` and Esc returns `ESC`. Hold Ctrl (Tab5) or the modifier key (T-Deck) with a letter for a chord such as `CHORD + 'x'`.

### Pixels

Colors are RGB565 numbers: use the theme constants or `rgb()`.

| function                     | what it does |
|------------------------------|---------|
| `rect(x, y, w, h, c)`        | filled rectangle |
| `box(x, y, w, h, c)`         | empty rectangle (outline only) |
| `pix(x, y, c)`               | one pixel |
| `line(x0, y0, x1, y1, c)`    | line |
| `circle(x, y, r, c)`         | circle outline |
| `disc(x, y, r, c)`           | filled circle |
| `text(x, y, s, c)`           | text at a pixel position; a fifth argument is the background color (normally `BG`). Each character takes up `FW` x `FH` |
| `rgb(r, g, b)`               | color from three components 0..255 |
| `screen(n)`                  | 1 = full screen, 0 = window with bars (clears the screen) |

### Time and sound

| function       | what it does |
|----------------|---------|
| `sleep(ms)`    | pause in milliseconds (updates the screen; keys pressed in the meantime are not lost) |
| `ticks()`      | milliseconds since power-on: useful for measuring intervals |
| `clock(i)`     | clock: 0 hour, 1 minutes, 2 seconds, 3 day, 4 month, 5 year, 6 day of the week (0 = Sunday) |
| `awake()`      | signals activity: called periodically, it prevents the screen from turning off automatically |
| `beep(hz, ms)` | sound (honors the system volume; does not block) |
| `exit()`       | ends the app immediately |

### Numbers

| function      | what it does |
|---------------|---------|
| `rnd(n)`      | random number from 0 to n-1 (`rnd(6) + 1` is a die) |
| `abs(n)`      | absolute value |
| `min(a, b)` `max(a, b)` | smaller / larger of the two |

### Strings

| function           | what it does |
|--------------------|---------|
| `len(s)`           | length in bytes (accented letters take 2 bytes) |
| `str(v)`           | converts to a string (arrays become `[1, 2, 3]`) |
| `num(s)`           | converts `"42"` to 42; `nil` if it is not an integer |
| `chr(n)`           | character with code n (0..255). 128..159 are the BlackDeck symbols: 128 `─` 129 `│` 130-133 corners `┌┐└┘` 140 `█` 141 `▀` 142 `▄` 145-147 `░▒▓` 148-151 arrows `←↑→↓` 152 `•` 153 `▶` 154 `◀` 155 `▲` 156 `▼` 157 `■` 159 `✓` |
| `sub(s, i, n)`     | n characters of s starting at i (from 0); without n, up to the end |
| `find(s, t)`       | position of t within s, or -1; a third argument is the position to search from (t at most 64 characters) |
| `type(v)`          | `"number"`, `"string"`, `"array"` or `"nil"` |

### Arrays

| function        | what it does |
|-----------------|---------|
| `array(n)`      | new array of n zeros; `array(n, v)` fills it with v |
| `push(a, v)`    | appends v at the end |
| `pop(a)`        | removes and returns the last element |
| `len(a)`        | number of elements |

Arrays are passed by reference: a function that modifies `a[0]` modifies
the caller's array. `a == b` is true only if they are the same array.

### Files

| function            | what it does |
|---------------------|---------|
| `load(path)`        | contents of the file as a string, `nil` if it does not exist (or exceeds 256 KB) |
| `save(path, v)`     | writes v (converted to a string) to the file: 1 on success, 0 otherwise |

Paths are BlackDeck's own: `"/sd/..."` for the card, `"/int/..."` for
the internal storage (always there, even without a card).

## Constants

| constant                 | value |
|--------------------------|--------|
| `W` `H`                  | width (320 or 1280) and height in pixels of the app area |
| `COLS` `ROWS`            | columns and rows of the console |
| `FW` `FH`                | width and height of a character in pixels |
| `FG` `BG` `DIM` `HI`     | theme colors: text, background, dim, highlighted |
| `UP DOWN LEFT RIGHT OK ENTER BKSP TAB ESC TOUCH CHORD` | key codes |

## Errors, interruption and limits

Press `^q` (Ctrl on Tab5 or the T-Deck modifier plus `q`) to interrupt a running app, even inside a loop.
The VM handles this shortcut. Full-screen apps can show `^q:quit` themselves.
Apps with the standard bars already have this hint. The quick app switch (`^space`) also closes the running app.

**Errors**: both the ones in the source (found before starting) and the ones at
run time show a box with file, line and explanation, then you go back
to the list. An app cannot hang or crash the device.

| limit                                | value |
|--------------------------------------|--------|
| source file size                     | 256 KB |
| memory for strings and arrays        | 1 MB (reclaimed automatically: you can create strings on every pass of a loop without running out) |
| compiled program                     | 64 KB of bytecode (thousands of lines) |
| global variables                     | 256 |
| functions                            | 128, with at most 16 parameters |
| local variables per function         | 64 (each `for` uses 2 hidden ones) |
| distinct string literals             | 512 |
| nested calls (recursion)             | 128 |
| nested loops                         | 16 |
| nesting of parentheses and blocks    | about 30 levels |
| name length                          | 23 characters |
| elements of an array                 | 131072 (memory permitting); 1024 in a `[...]` literal |

Exceeding a limit produces a clear error (`stack overflow`, `out of memory`,
`nesting too deep`, `program too large`...), never a hang.

## Example apps

In each flavour’s `app/` directory, all under 150 lines and meant to be read and modified:

| file          | what it shows |
|---------------|-------------|
| `clock.bda`   | seven-segment clock with date: `clock`, `rect`, loop with `inkey` + `sleep`, `awake` |
| `dice.bda`    | up to 5 dice and a coin flip: `rnd`, `disc`, animation, `beep` |
| `calc.bda`    | calculator with parentheses: a recursive parser written in the language itself, `input`, strings |
| `guess.bda`   | guess the number, with a saved high score: `input`, `num`, `load`/`save` |
| `doodle.bda`  | full-screen drawing with trackball and touch: `screen(1)`, `TOUCH`, `tx`/`ty`, array as a grid |
| `spiro.bda`   | spirograph curves: sine with integers only (table), `line`, `rgb` |
| `timer.bda`   | stopwatch with laps and countdown: `ticks`, giant digits from a 3x5 font |
| `life.bda`    | Conway's game of life: arrays, nested loops, redrawing only the cells that changed |

### Useful tricks

- **No decimals**: work in thousandths (`x * 1000 / y`) or with tables, like `spiro.bda`.
- **No bitwise operators**: `m / 64 % 2` reads bit 6 of `m` (see `clock.bda`).
- **Centering text**: `text((W - len(s) * FW) / 2, y, s, FG)`.
- **Smooth animations**: redraw only what changes and end every frame with `sleep(...)`.
- **Multiple values from a function**: return an array, `return [x, y]`.
