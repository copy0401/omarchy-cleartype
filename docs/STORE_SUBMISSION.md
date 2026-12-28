# Listing on plugins.omarchy.org

The marketplace accepts Omarchy shell plugins hosted in a public GitHub
repository. This repository is both:

- the **Omarchy ClearType desktop app** (Qt 6 / QML, app ID
  `copy0401.cleartype`), and
- a single Omarchy **bar-widget plugin** with the same ID
  (`copy0401.cleartype`), whose entry point is `plugin/BarWidget.qml`.

## Repository checklist

Already present in the repository root:

- `manifest.json` — plugin ID `copy0401.cleartype`, kind `bar-widget`,
  entry point `plugin/BarWidget.qml`
- `README.md` — features, dependencies, installation and removal
- `LICENSE` — MIT
- `preview.png` — store preview image (1290×1013 PNG)
- locale catalogs for the app: `en`, `zh-TW`, `zh-CN`, `ja`, `ko`, `da`

Local checks:

```bash
omarchy plugin validate .
bin/test
```

## Submission metadata

- **Repository URL:** https://github.com/copy0401/omarchy-cleartype
- **Title:** `[Plugin]: Omarchy ClearType`
- **Category:** `System`
- **Tags:** `system`, `launcher` (choose one to three from the allowed list)
- **Suggested missing tag:** `fonts` (optional; reviewers decide)

## Issue body (ready to paste)

```markdown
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
```

Before submitting, confirm every checklist statement is true and that you
approve creating the issue. Then open it with:

```bash
gh issue create \
  --repo omacom/omarchy-plugin-marketplace \
  --title "[Plugin]: Omarchy ClearType" \
  --body-file docs/submission-body.md
```

The files `.github/ISSUE_TEMPLATE/submit-plugin.yml` and `SUBMISSION.md` in
`omacom/omarchy-plugin-marketplace` are the source of truth for the headings.
Approval is bound to the exact validated commit, so push any changes before
creating the issue and avoid force-pushing afterwards.
