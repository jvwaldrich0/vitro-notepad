<div align="center">

<img src="data/icon.svg" alt="" width="96">

# Vitro Notepad

**Text that is never lost, in dark and light glass, for KDE Plasma 6.**

![KDE Plasma 6](https://img.shields.io/badge/KDE_Plasma-6-1D99F3?logo=kde&logoColor=white)
![Qt 6](https://img.shields.io/badge/Qt-6-41CD52?logo=qt&logoColor=white)
[![GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-green)](LICENSE)

<img src="docs/dark.webp" alt="A Python file in dark glass, with its code colored and every match of a search marked, next to a note that was never saved" width="860">
<img src="docs/light.webp" alt="A letter in light glass, with a line that isn't saved yet" width="860">

</div>

Made to sit next to [Vitro](https://github.com/jvwaldrich0/vitro), [Vitro Images](https://github.com/jvwaldrich0/vitro-images) and [Vitro Monitor](https://github.com/jvwaldrich0/vitro-monitor). It works with any Plasma theme, and follows your colors and accent.

- **Nothing to lose**: what you write is kept while you write it. Close the window, end the session or cut the power, and it is there at the next start, saved or not.
- **The same bytes**: encoding, byte order mark, line endings (mixed ones too), a last line without an end, and bytes that aren't text at all are saved as they were.
- **Big files**: more than 100 MB, or one line of that size, open without freezing the window.
- **Tabs**, that move, reopen and come back.
- **Find and replace**, with every match marked, letter case, whole words and regular expressions.
- **Code in color**, in more than 300 languages.
- **Encodings**: UTF-8, UTF-16, UTF-32, Windows, ISO, KOI8, Shift-JIS, EUC, GB18030, Big5 and more, found by themselves or chosen.
- **It says so** when another program changes or deletes the file, when the file is read-only, and when a letter doesn't exist in its encoding. It never decides for you.
- **Any width**: a narrow window has everything too.

## How light

Measured against gedit 51.1, one after the other in the same virtual screen, from the start of the program to the text on the screen:

| | Vitro Notepad | gedit |
|---|---|---|
| Start, small file | 0.13 s | 0.17 s |
| Start, 24 MB of text | 0.13 s | 0.47 s |
| Start, 117 MB of text | 0.31 s | refused: "The size of the file is too big" |
| Start, one line of 20 MB | 0.16 s | between 8 and 15 s |
| Memory (PSS), small file | 44 MB | **28 MB** |
| Memory, 24 MB of text | 91 MB | 106 MB |
| Memory, 117 MB of text | 266 MB | |
| Memory, one line of 20 MB | 85 MB | 2130 MB |
| Processor, doing nothing | 0% | 0% |

The first start of each was slower: 0.20 s and 0.24 to 0.26 s. gedit is lighter with small files. With 120 MB open, no action (open, scroll, type, find, save) held the window for more than about 10 ms.

Animations and scrolling run at 59 to 64 frames per second with software rendering, without a graphics card.

## Good to know

- **What isn't saved is kept** in `~/.local/state/vitro-notepad`, readable only by you, half a second after each change. A crash can take what was written in that half second. With very large files it takes longer, up to 30 seconds.
- **Closing the window asks nothing**, because nothing is lost. Closing a tab with text that isn't saved asks.
- **A file is replaced in one step**: if the disk is full or something fails, the old one is whole. Links, permissions, owner and extended attributes stay. Where a file can't be replaced (it has more than one name, or its folder is closed to you), it is written in place, after your text and the old content are safe.
- **Bytes that aren't text** in the file's encoding are shown as `�` and saved as they were. A binary file is shown and locked; "Edit anyway" unlocks it.
- **Windows don't mix**: starting it again opens a tab in the window that runs. `--new-window` makes another, and each keeps its own texts.
- A line longer than 8000 letters is shown in pieces of that size. The file isn't changed.
- Code has color up to 8 million letters.
- From a terminal: `vitro-notepad +12 file` goes to line 12, and `date | vitro-notepad --note` keeps a note without opening a window.

### Dynamic Island

[Dynamic Island](https://github.com/jvwaldrich0/dynamic-island) takes a quick note, in its panel or beside it, and opens it here. Both work on the same file, so what you save here is there too. That is in [a pull request](https://github.com/jvwaldrich0/dynamic-island/pull/52), not in a release yet.

## Not here

Printing, spell checking, plugins, a side panel with files, split view, more than one cursor, sorting and joining lines, regular expressions over more than one line, and files on the network through KIO. gedit or Kate have these.

## Install

You need Qt 6.9 or later, KWindowSystem 6, KSyntaxHighlighting 6, CMake and a C++20 compiler. On Arch Linux:

```sh
sudo pacman -S --needed base-devel git cmake qt6-declarative qt6-svg qt6-tools kwindowsystem syntax-highlighting
git clone https://github.com/jvwaldrich0/vitro-notepad
cd vitro-notepad
./install.sh
```

It installs for your user only, in `~/.local`. **Your default text editor stays as it is.** So that this is true even where no default was ever chosen, the app doesn't announce itself for text files: open them from its window, by dragging, or with "Open with" and "Other application" in Dolphin. To make it the default for plain text:

```sh
xdg-mime default io.github.jvwaldrich0.VitroNotepad.desktop text/plain
```

`./install.sh --remove` takes it out, and leaves the preferences and the texts that weren't saved.

## Keyboard

| Keys | |
|---|---|
| `Ctrl+N` or `Ctrl+T`, `Ctrl+Shift+N` | New tab, new window |
| `Ctrl+O`, `Ctrl+R` | Open, recent files |
| `Ctrl+S`, `Ctrl+Shift+S` | Save, save as |
| `Ctrl+Shift+R` | Load the file again |
| `Ctrl+W`, `Ctrl+Shift+T` | Close the tab, open it again |
| `Ctrl+Tab`, `Ctrl+Shift+Tab`, `Alt+1` to `Alt+9` | Next tab, previous tab, a tab |
| `Ctrl+Shift+Page Down`, `Ctrl+Shift+Page Up` | Move the tab |
| `Ctrl+F`, `Ctrl+H` | Find, find and replace |
| `F3` or `Ctrl+G`, `Shift+F3` or `Ctrl+Shift+G` | Next match, previous match |
| `Ctrl+I` | Go to a line |
| `Ctrl+Z`, `Ctrl+Shift+Z` | Undo, redo |
| `Ctrl+D` | Delete the line |
| `Tab`, `Shift+Tab` with lines selected | Indent, take back |
| `Ctrl++`, `Ctrl+-`, `Ctrl+0`, `Ctrl` + mouse wheel | Size of the text |
| `Alt+Z` | Wrap long lines |
| `F10`, `F11` | Menu, full screen |
| `Ctrl+,` | Preferences |
| `Ctrl+Q` | Close |

## Status

Early, and developed on one machine: Arch Linux, Plasma 6.7, Qt 6.12.

- Tested on X11 and on Wayland (KWin), in virtual screens, with software rendering and with OpenGL on the processor.
- The tests kill the app while it writes, fill the disk, close folders, change and delete the file from outside, and compare the bytes, in three locales.
- Not tried: a file dragged onto the window, a real touchpad, a real power cut, a real graphics card, input methods for Chinese or Japanese, a screen reader, right-to-left text beyond simple lines, folders on the network.

The interface is in English, Portuguese and Spanish; the languages are in `i18n/`. To run the tests: `cmake --build build --target tst_notepad && ctest --test-dir build`.

## License

[GPL-3.0-or-later](LICENSE). See [AUTHORS](AUTHORS).
