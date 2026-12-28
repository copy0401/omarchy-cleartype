![Omarchy ClearType](preview.png)

# Omarchy ClearType

Preview and set the fonts and their rendering on Omarchy Linux, in the spirit
of Windows' ClearType tuner. The app ID is `copy0401.cleartype`.

The left side renders the same sample text four times, once per hinting
strength — `none`, `slight`, `medium`, `full` — with your current font, size,
antialiasing, subpixel order, and LCD filter. Click a sample to pick it. The
right side edits the font stack (system font, system text size, terminal font,
terminal font size, GTK scaling and font size) and the rendering settings
(antialiasing, subpixel order, LCD filter).

GTK scaling is read-only: it is derived from the text size and GTK font point
size with the same formula as `omarchy-display-text-size`:
`round(gtkPt * textSize / 12) / gtkPt`.

The interface follows Omarchy's language setting and ships in English, 繁體中文,
简体中文, 日本語, 한국어, and Dansk. The Simplified Chinese catalog is translated
directly from the English source rather than converted from Traditional
Chinese.

Nothing changes until you Apply. Applying first copies every touched config
into `~/Work/font-setting-backups/` (timestamped `.bak.<epoch>` files, grouped
by source directory) and then writes the settings atomically:

- `~/.config/fontconfig/fonts.conf` — font family mapping and rendering
- `~/.config/foot/foot.ini`, `alacritty/alacritty.toml`, `kitty/kitty.conf`,
  `ghostty/config` — terminal font family and size
- `~/.config/omarchy/shell.toml` — shell text size
- gsettings `org.gnome.desktop.interface` — GTK font, scaling, hinting,
  antialiasing, subpixel order

Revert discards unapplied edits. The app only writes configuration files when
you explicitly press Apply (or `Space`).

## Shortcuts

| Key | Action |
|-----|--------|
| Space | Apply the settings |
| Escape | Revert the changes |
| ? | Show or hide the shortcuts |
| Q | Quit |

## Installation

### Dependencies

- Qt 6: Core, Gui, Network, Qml, Quick, QuickControls2, DBus, Test (build)
- `qt6-svg` for the icon engine
- `pango-view` and `fontconfig` at run time for the previews
- `gsettings` (GLib) at run time; the app applies font changes through it
- `cmake` and a C++17 compiler to build

On Arch Linux / Omarchy:

```bash
sudo pacman -S --needed base-devel cmake pango fontconfig glib2 \
  qt6-base qt6-declarative qt6-svg
```

### Build and install the desktop app

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
```

`cmake --install` puts the binary `omarchy-cleartype`, the
`copy0401.cleartype.desktop` launcher entry, and the
`copy0401.cleartype.svg` icon under `~/.local`, so the app appears in the
Omarchy app launcher with the expected Wayland app ID.

### Install the Omarchy bar shortcut

The repository root is also an Omarchy shell plugin (`copy0401.cleartype`) that
adds an **Aa** button to the bar to launch the desktop app:

```bash
omarchy plugin add https://github.com/copy0401/omarchy-cleartype --enable
```

The bar button only launches the `omarchy-cleartype` binary, so install the
desktop app above first.

## Removal

Remove the desktop app files installed under `~/.local`:

```bash
rm -f ~/.local/bin/omarchy-cleartype
rm -f ~/.local/share/applications/copy0401.cleartype.desktop
rm -f ~/.local/share/icons/hicolor/scalable/apps/copy0401.cleartype.svg
rm -rf ~/.local/share/licenses/copy0401.cleartype
```

Remove the shell plugin, if installed:

```bash
omarchy plugin remove copy0401.cleartype
```

Configuration backups remain in `~/Work/font-setting-backups/`; delete that
directory yourself if you no longer need them. To restore a backup manually,
copy the `.bak.<epoch>` file over the current file (gsettings backups are text
files listing the previous keys and values).

## License

MIT. See [LICENSE](LICENSE).

## Publishing to plugins.omarchy.org

The submission metadata and ready-to-paste issue body are in
[docs/STORE_SUBMISSION.md](docs/STORE_SUBMISSION.md).
