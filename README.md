<div align="center">
  <img src="packaging/textbook.svg" width="96" alt="">
  <h1>
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="packaging/title-dark.svg">
      <img src="packaging/title-light.svg" width="480" alt="Textbook">
    </picture>
  </h1>
<p>
  <strong>A simple text editor for dwm-titus.</strong><br>
  <sub><em>A fork of <a href="https://github.com/omacom/plain">Plain</a></em></sub>
</p>
  <p>
    <a href="#install">Install</a> |
    <a href="#make-it-your-editor">Set it up</a> |
    <a href="#keyboard-shortcuts">Shortcuts</a> |
    <a href="#how-it-protects-your-files">File safety</a> |
    <a href="#development">Development</a>
  </p>
</div>

![Textbook editing hotkeys.toml, with the files of its folder beside it](docs/textbook.png)

Textbook opens a config file, lets you change it, and saves it without surprises. Ctrl+S saves, Ctrl+Z undoes and Ctrl+F finds. There are no modes to learn and no plugins to install, and it wears the same colors as the rest of [dwm-titus](https://github.com/ChrisTitusTech/dwm-titus).

## What you get

| Feature | What it means |
| --- | --- |
| **Familiar keys** | The shortcuts other editors use, all listed on F1. |
| **Careful saving** | A crash can't leave half a file, and a change made by another program is never overwritten without asking. |
| **Your theme** | The active dwm-titus theme, followed live, with text that stays readable in light and dark. |
| **Files beside the text** | Browse, create, rename, move and delete the files of a folder without leaving the window. |
| **Colored code** | TOML, INI, JSON, YAML, Lua, shell and CSS. |
| **Find and replace** | Matches counted as you type, with an optional match-case. |

<table>
  <tr>
    <td><img src="docs/replace.png" alt="Find and replace, with the number of matches"></td>
    <td><img src="docs/menu.png" alt="The menu of a file: Rename, Duplicate and Delete"></td>
  </tr>
  <tr>
    <td><img src="docs/rename.png" alt="Renaming a file"></td>
    <td><img src="docs/shortcuts.png" alt="The list of keyboard shortcuts"></td>
  </tr>
</table>

## Install

### Fedora

Build the package from a clone of this repository, then install it:

```sh
sudo dnf install git rpm-build 'dnf-command(builddep)'
sudo dnf builddep packaging/rpm/textbook.spec
packaging/rpm/build.sh
sudo dnf install release/textbook-[0-9]*.x86_64.rpm
```

The build runs the tests too, so it takes a few minutes. `sudo dnf remove textbook` uninstalls it.

### Other distributions

You need CMake 3.21 or newer, a C++17 compiler, and Qt 6 with its Declarative (Qt Quick) and SVG modules; Qt 6.11 and 6.12 are tested. This installs Textbook in `/usr/local`:

```sh
bin/build
sudo cmake --install build
```

## Make it your editor

**Open text files with it.** On dwm-titus:

```sh
dwm-default-apps set-mime text/plain textbook.desktop
```

**Give it a hotkey.** Add a line to the `keys` list in `~/.config/dwm-titus/hotkeys.toml`. It works as soon as you save:

```toml
{ mod="SUPER SHIFT", key="e", desc="Text editor", func="spawn", exec=["textbook"] },
```

**Use it from the terminal.** Programs such as `git` wait until you close the window:

```sh
export EDITOR=textbook
```

## Using Textbook

```sh
textbook ~/.config/dwm-titus/hotkeys.toml    # a file
textbook +42 ~/.bashrc                       # a file, at line 42
textbook ~/.config/dwm-titus                 # a folder, with its files shown
SUDO_EDITOR=textbook sudoedit /etc/fstab     # a file that belongs to root
```

Each window holds one file. Ctrl+N opens another window, or makes a new file while the file list is showing.

### The file list

Ctrl+B shows or hides the files in the current folder, and Ctrl+Tab moves between them and the text. Start typing a name to jump to it, and press Enter to open it.

Right-click a file, or press Alt+Enter, to rename, duplicate or delete it. Deleted files go to the trash. Drag a file onto a folder to move it there. If you rename or move the file you're editing, it stays open with your changes.

### Keyboard shortcuts

| Key | Action |
| --- | --- |
| Ctrl+S / Ctrl+Shift+S | Save / save as |
| Ctrl+O | Open |
| Ctrl+W | Close |
| Ctrl+Z / Ctrl+Shift+Z | Undo / redo |
| Ctrl+F / Ctrl+H | Find / find and replace |
| Enter / Shift+Enter | Next / previous match, in the find bar |
| F3 / Shift+F3 | Next / previous match, from anywhere |
| Ctrl+Enter | Replace all, in the find bar |
| Ctrl+G | Go to line |
| Ctrl+/ | Comment or uncomment |
| Tab / Shift+Tab | Indent / outdent |
| Alt+Z | Word wrap |
| Ctrl+Plus / Ctrl+Minus / Ctrl+0 | Larger / smaller / normal text |
| Ctrl+B | Show or hide the files |
| Ctrl+Tab | Move between the files and the text |
| F1 | Show every shortcut |

In the file list:

| Key | Action |
| --- | --- |
| Enter | Open |
| Ctrl+N / Ctrl+Shift+N | New file / new folder |
| F2 | Rename |
| Delete | Move to the trash, after asking |
| Alt+Enter | Rename, duplicate or delete |
| Ctrl+H | Show or hide hidden files |

## How it protects your files

One wrong byte in a config file can keep a program from starting, so Textbook:

- **Writes the whole file or none of it.** A save goes to a temporary file that then takes the old one's place.
- **Checks before every save.** If another program changed or deleted the file since you last saw it, Textbook asks what to do.
- **Keeps links as links.** A linked config is saved where it really lives. If the link starts pointing somewhere else, you're asked first.
- **Changes only what you change.** Line endings, the byte-order mark and the final newline stay as they were. A file that mixes Windows and Unix line endings is the one exception, and you're told when it opens.
- **Asks when replacing isn't safe,** such as when it would lose hard links, the file's owner, special permissions or extended attributes.
- **Never opens what it can't save back.** Only UTF-8 text opens. A file you're not allowed to change opens read-only, with a pointer to `sudoedit`.

## Theme and settings

Textbook reads the active theme from `~/.config/dwm-titus/themes.toml`, or from the copy dwm-titus keeps in `~/.local/share/dwm-titus/config/themes.toml` if you don't have one. Change the theme and open windows change with it. Without either file, it uses Nord.

These are the 15 themes that come with dwm-titus, each with the line that selects it in `themes.toml`:

![The 15 dwm-titus themes, each with sample code in Textbook's colors and the theme's palette](docs/themes.svg)

Some themes have colors that are hard to read as text. Textbook makes those darker or lighter until they reach a contrast of 4.5:1, the minimum the WCAG accessibility guidelines set for text. The tests check this in all 15 themes.

The font is your system's `monospace` font. Text follows the desktop's text scaling as it was when the window opened.

There is no settings window. Your text size and word wrap are remembered in `~/.config/textbook/settings.conf`.

## Good to know

- Textbook is made for config files. It asks before opening anything over 1 MB or with very long lines, because those can be slow.
- The Open and Save As dialogs are the desktop's own, and need `xdg-desktop-portal`.
- The interface is in English.

## Development

Textbook is written in C++ and Qt Quick.

```sh
bin/build      # builds build/textbook
bin/test       # builds, then runs the tests without opening a window
bin/test -V    # the same, showing each test
```

| Folder | Contents |
| --- | --- |
| `src/` | The app: `.qml` files for the interface, C++ for files, themes and code colors |
| `tests/` | The tests, and the dwm-titus themes they check |
| `packaging/` | The launcher entry, the icon and the Fedora package |

## Credits

Textbook is a fork of [Plain](https://github.com/omacom/plain), Omarchy's text editor for config files. The themes in `tests/themes.toml` come from [dwm-titus](https://github.com/ChrisTitusTech/dwm-titus).

## License

[MIT](LICENSE)
