### Repository URL

https://github.com/copy0401/omarchy-cleartype

### Category

System

### Tags

system, launcher

### Suggest a missing tag

fonts

### Maintainer notes

The repository is primarily a Qt 6 / QML desktop app (app ID
`copy0401.cleartype`) that previews font hinting and applies font and rendering
settings. Its Omarchy shell plugin is a small `bar-widget` ("Aa") that runs
`omarchy-cleartype`; the desktop app must be installed with
`cmake --install build --prefix ~/.local` before the bar button can launch it.
The app only writes configuration when the user presses Apply, backs up every
touched file first, and ships with its own font catalogs for English, zh-TW,
zh-CN, ja, and ko.

### Submission checklist

- [x] The repository is public and contains installation and removal instructions.
- [x] I have documented the plugin license and any external dependencies.
- [x] I confirm that I own or have permission to submit this plugin and its preview assets.
- [x] The plugin does not overwrite user configuration without explicit consent.
- [x] I understand that approval is for listing and is not a security review.
