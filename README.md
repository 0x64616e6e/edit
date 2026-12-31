# edit

A plain text editor for 9front that says on the screen how to use it.

```
 /usr/glenda/notes.txt                     not saved  line 3
 ------------------------------------------------------------
 Shopping:
 - bread
 - coffee

 ------------------------------------------------------------
 Ctrl +  O Open   S Save   N New   F Find   Z Undo   Q Quit
         C Copy   X Cut    V Paste ...
```

Everything works from the keyboard. The mouse is optional. There are no modes
and no command language: you type, and text appears.

It is one C file that uses only what comes with 9front. It works in plain rio
and in [9/UX](https://github.com/progrium/9ux).

## Build and install

On 9front, in this folder:

```
mk install
```

That puts it in `/$objtype/bin/edit`. Use `mk` alone to build `6.out` (on amd64)
and try it first. `mk clean` removes what was built.

## Start it

| Command | What it does |
|---|---|
| `edit` | an empty page |
| `edit notes.txt` | opens the file, or starts a new one with that name |
| `edit view.c:356` | opens the file at line 356 |
| `edit /usr/glenda` | shows that folder, to choose a file from |

It takes over the window until you quit.

## Keys

The main ones are always at the bottom of the window. Asking a question or
showing a list changes them to the ones that work there.

| Keys | What they do |
|---|---|
| Ctrl+O | open: type part of a name, choose with the arrows, press Enter |
| Ctrl+S, Ctrl+Shift+S | save, save as |
| Ctrl+N, Ctrl+Q | new page, quit |
| Ctrl+F | find: Enter for the next one, Up for the one before |
| Ctrl+L | go to a line |
| Ctrl+Z, Ctrl+Y | undo, redo |
| Ctrl+C, Ctrl+X, Ctrl+V, Ctrl+A | copy, cut, paste, select all |
| Arrows, Home, End, Page Up, Page Down | move |
| Ctrl+Left, Ctrl+Right | move by a word |
| Ctrl+Home, Ctrl+End | go to the start or end of the file |
| Shift with any of these moves | select |

In the list of files, Backspace goes to the folder above, and a typed `/` goes
into the folder just named, so you can type a whole path. Files whose names
start with a dot are shown once you type a dot.

With the mouse: click to move, drag to select, double-click for a word, turn
the wheel to scroll, and click a key at the bottom to use it.

## How it looks after your text

- **Quitting, opening another file or starting a new page** asks first if there
  are unsaved changes.
- **If the window is closed with unsaved text**, the text goes to
  `$home/lib/edit`, and is offered the next time that file is opened. A power
  cut or a crash of the whole system can still lose it.
- **If something else changed the file** while it was open, it asks before
  saving over it.
- **It opens only plain UTF-8 text.** Saving anything else could damage it.
- **It never tidies a file.** Line endings and a missing last newline stay as
  they were.

## Settings

`tabstop` sets how wide a tab looks, in digits; it is 4 if not set. `font`
chooses the font, as for other 9front programs.

## Opening files by double-click in 9/UX

9/UX asks the plumber what opens a file. This rule gives every file to `edit`,
one window each:

```
type is text
data matches '.+'
arg isfile $0
plumb start window -m edit $file
```

Save it in a file and copy that to `/mnt/plumb/rules` once the desktop is up.
It replaces the rules that were there.

## Limits

- No replace, tabs or colors.
- Files over 64 MB are refused.
- Find ignores capitals and can't look for a line break.
- Pictures and other files that aren't text give a message.

## Author and license

Written by [0x64616e6e](https://github.com/0x64616e6e) <daniel@este.systems>.
Written with the help of Claude. Sponsored by Este Systems.

MIT licensed; see [LICENSE](LICENSE).
