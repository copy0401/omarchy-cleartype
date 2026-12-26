![Omarchy ClearType](docs/screenshot.png)

# Omarchy ClearType

Preview and set the fonts and their rendering on Omarchy Linux, in the spirit
of Windows' ClearType tuner.

The left side renders the same sample text four times, once per hinting
strength — `none`, `slight`, `medium`, `full` — with your current font, size,
antialiasing, subpixel order, and LCD filter. Click a sample to pick it. The
right side edits the font stack (system font, system text size, terminal font,
terminal font size, GTK scaling and font size) and the rendering settings
(antialiasing, subpixel order, LCD filter).

Nothing changes until you Apply. Applying first copies every touched config
into `~/Work/font-setting-backups/` (timestamped `.bak.<epoch>` files, grouped
by source directory) and then writes the settings atomically:

- `~/.config/fontconfig/fonts.conf` — font family mapping and rendering
- `~/.config/foot/foot.ini`, `alacritty/alacritty.toml`, `kitty/kitty.conf`,
  `ghostty/config` — terminal font family and size
- `~/.config/omarchy/shell.toml` — shell text size
- gsettings `org.gnome.desktop.interface` — GTK font, scaling, hinting,
  antialiasing, subpixel order

## Shortcuts

| Key | Action |
|-----|--------|
| Space | Apply the settings |
| Escape | Revert the changes |
| ? | Show or hide the shortcuts |
| Q | Quit |

## Building

Qt 6 (Core, Gui, Network, Qml, Quick, QuickControls2, DBus, Test) and
`pango-view` at run time for the previews.

```bash
bin/build
bin/test
cmake --install build --prefix ~/.local
```

`cmake --install` puts the binary, `.desktop` entry, and icon under `~/.local`
so the app appears in the Omarchy app launcher. Without Omarchy or the theme
palette it falls back to a dark palette with `#FFD60A`.

## License

MIT.
