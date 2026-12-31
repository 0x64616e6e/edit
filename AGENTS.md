# Working on edit

A keyboard-first text editor for 9front. One file, `edit.c`, in Plan 9 C.
README.md says what it does for the user; keep it true when you change that.

## What it must stay

- Someone who has never used Plan 9 can open, change and save a file unaided.
- Every action works from the keyboard, and its key is shown on the screen. The
  mouse never has an action of its own.
- No modes, no command language.
- Messages are plain sentences that say what to do next.
- Only 9front's own libraries. Nothing from 9/UX: it must work in plain rio.
- Never lose text. If a change touches saving, closing or undo, test it.

Ask the user before adding anything that breaks one of these.

## Build and test

`mk` builds `6.out` on amd64; `mk install` puts it in `/$objtype/bin/edit`. It
builds only on 9front. Try `6.out` before installing.

You can't see the screen, so say what the user should look at. Checks that
catch most mistakes:

1. Open a file, change it, undo everything, save: `cmp` with a copy is silent.
2. Do that with a file that has no last newline, and one with accents.
3. Save as over an existing file: it asks.
4. Change the file from another window, then save: it asks.
5. Close the window with unsaved text, open the file again: it offers it back.
6. Open a program such as `/bin/cat`: refused, and what was open is still there.
7. Hold Shift with the arrows across a long, wrapped line.
8. Replace from the middle of a file, answering N, Y, then A. Undo it all and
   save: `cmp` with a copy is silent.
9. Turn line numbers on in a file of 9 lines, then add a tenth: nothing jumps.

## How it works

- The text is one array of runes, `t`, of length `nt`. `p` is the cursor, `a`
  the other end of the selection; equal means nothing is selected.
- Rows on the screen are not stored. `nextrow`, `rowof` and `rowend` work them
  out from the text. `top` must always be the start of a row; `show` makes sure
  of it and brings the cursor into view.
- Every change to the text goes through `change`, which records it in `ops` for
  undo. Only `change`, `undo` and `redo` may call `splice`.
- `iop != saved` means there are unsaved changes.
- `mode` says who gets the keys: the text, a list of files, a line being typed,
  or a question. Each mode has its own row in `hints`, in the same order.
- `nextfrom` finds what replace should show next. `wrapped` means it has gone
  round to the start, and it then stops at `rstart`.
- Line numbers take `gut` pixels to the left of `body`. `layout` sets it, and
  calls `show` when the rows change.
- `pend` is what to do once a question or a save is finished, such as quit.
- `redraw` draws everything into `back`, then copies it to the window.

To add a command: a case in `editkey`, a line in `edithints`, a row in
README.md.

## Traps

- Shift is known only from `/dev/kbd`. With Ctrl and Shift together, the letter
  arrives as itself, not as a control character; `kbdproc` turns it back.
- Backspace is Ctrl+H, Tab is Ctrl+I and Enter is Ctrl+J, so those three letters
  can't be commands. Ctrl+M is treated as Enter too.
- 9/UX keeps the Windows key for its own shortcuts.
- Closing the window arrives as a note. `savecopy` runs from there, so it must
  not allocate memory.
- `mouse.h` already declares `enter`. libc and libdraw take other short names.
- Declare functions before use; the compiler insists.

## Style

style(6), and the code around what you change. Comments say why. Prefer the
smallest change that does the job. If the folder is a git repository, commit
each finished step with `git/commit -m 'why' file` on 9front.
