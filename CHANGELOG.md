# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- View > Theme chooses the colours: Follow System, as before, or always
  Light or always Dark, whatever the system uses. The choice is remembered.
- Packages for Debian 13 and Ubuntu 24.04, attached to each release from
  this one on: `sudo apt install ./inkwell_…deb` installs Inkwell with what
  it needs, and `cpack` builds one from a release build.
- Images: Ctrl+V pastes a copied image or image file, and dropping one in
  works too. It shows in the page, on a line of its own, no wider than the
  text. The image is stored in the notebook, and the page holds a line of
  Markdown for it, such as `![](attachment:3f9a0c1d2e4b5a6f.png)`, which
  shows instead while the cursor is on it. Images no page shows any more are
  deleted the next time Inkwell starts. The notebook is upgraded for images
  on the first start; earlier versions then refuse to open it.
- A click selects an image. Drag the handle at its corner to resize it;
  the width is kept in its line, as `![|300](attachment:…)`. Delete removes
  it, Ctrl+C copies it, and a double-click edits its Markdown. Its context
  menu fits it to the width of the text, restores its own size, copies it,
  saves it to a file or deletes it.

### Fixed

- Folders collapsed in the sidebar stay collapsed when Inkwell starts again.
  Before, every folder holding a page open in a tab was expanded again.

## [0.4.0] - 2026-11-10

Notes read like formatted pages while staying plain text: Markdown syntax
shows only on the line being edited, lists, tasks, quotes and rules are drawn
in its place, and links open with Ctrl+click. Text can be zoomed too.

The notebook format is unchanged, so 0.3.0 still opens notebooks used with
this version.

### Added

- Zoom: View > Zoom In (Ctrl++ or Ctrl+=), Zoom Out (Ctrl+-) and Reset Zoom
  (Ctrl+0), or Ctrl and the mouse wheel, make the text bigger or smaller in
  all tabs, from 50% to 300%. The text column widens along with it, and the
  zoom is remembered.
- Hidden Markdown syntax: outside the line with the cursor, heading #s,
  emphasis and code markers, and the brackets and URL of links are hidden, so
  notes read as formatted text. The line being edited shows its syntax as it
  is written. The text itself does not change. View > Hide Markdown Syntax
  turns it off, and the choice is remembered.
- Lists, tasks, quotes and rules drawn in place of their Markdown, outside the
  line with the cursor: bullets as dots, tasks as checkboxes, quotes with a
  bar beside them and rules as a line across. Click a checkbox to check or
  uncheck its task; it can be undone like any edit.
- Ctrl+click on a link, or a bare URL, opens it in the browser or mail
  client. The pointer becomes a hand while Ctrl is held over a link, and
  hovering a link shows where it goes. Only web (http, https, ftp) and
  mailto: addresses open, and a target starting with www. is a web page.
- F2 renames the open page while you are writing in it, not only what is
  selected in the sidebar. The name is edited in the sidebar, which shows if
  hidden, and Enter returns to the page.

## [0.3.0] - 2026-10-28

Nothing deleted by accident is lost any more, and Markdown is styled as you
type.

The first start upgrades the notebook for the trash. Earlier versions of
Inkwell refuse to open it afterwards rather than risk damaging it.

### Added

- Trash: deleting a page or folder moves it to the Trash instead of deleting
  it for good, without asking first. The Trash button at the bottom of the
  sidebar, or File > Trash…, opens a window to restore items or delete them
  permanently. Pages in the trash keep their text, including edits made just
  before deleting.
- Markdown highlighting: headings, bold, italic, strikethrough, inline code,
  fenced code blocks, quotes, lists, task lists, links and horizontal rules are
  styled as you type, with the syntax characters dimmed. The text stays plain;
  View > Markdown Highlighting turns it off, and the choice is remembered.

## [0.2.0] - 2026-10-28

Finding and organising notes: reorder pages and folders, jump to any page by
name, and search the text of all pages.

The first start upgrades the notebook with a search index of the existing
pages. Earlier versions of Inkwell refuse to open it afterwards rather than
risk damaging it.

### Added

- Reorder pages and folders, or move them into another folder, by dragging
  them in the sidebar.
- Move Up (Ctrl+Shift+Up) and Move Down (Ctrl+Shift+Down) for the selected
  page or folder, also in the sidebar's context menu.
- Quick switcher: File > Go to Page… (Ctrl+P) finds pages by name, with fuzzy
  matching, and opens the chosen one.
- Full-text search: File > Search in Pages… (Ctrl+Shift+F) finds the pages
  containing every word typed, ignoring case and accents, and shows the
  matching line. Choosing a result opens the page at the first match.

### Fixed

- Text could run past the right edge of the editor, with a horizontal scroll
  bar, after switching to a tab that was opened in the background.
- Closing the window with unsaved edits, for example after saving had failed,
  could crash Inkwell on exit.

## [0.1.1] - 2026-10-28

### Fixed

- The sidebar showed no folders or pages after restarting, although they were
  saved.

## [0.1.0] - 2026-10-27

The first release: the foundation of Inkwell.

### Added

- Sidebar with nested folders and pages: create, rename inline and delete.
- Tabbed plain-text editor with closable, movable tabs.
- Automatic saving on a background thread, after a short pause and at least
  every 2 seconds while typing, and whenever an editor loses focus or closes.
- Durable storage in SQLite (WAL, `synchronous=FULL`) with versioned schema
  migrations.
- Session restore: open tabs, cursor and scroll positions, expanded folders,
  sidebar and window layout.
- Graceful shutdown that saves everything on SIGTERM, SIGINT, SIGHUP and
  desktop logout.
- Single-instance protection per notebook, robust against crashed instances.
- Status bar showing save status and cursor position.
- `--database` option to open a notebook from any location.
- Desktop entry and icon for Linux.

[Unreleased]: https://github.com/Shezitt/inkwell/compare/v0.4.0...HEAD
[0.4.0]: https://github.com/Shezitt/inkwell/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/Shezitt/inkwell/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/Shezitt/inkwell/compare/v0.1.1...v0.2.0
[0.1.1]: https://github.com/Shezitt/inkwell/compare/v0.1.0...v0.1.1
[0.1.0]: https://github.com/Shezitt/inkwell/releases/tag/v0.1.0
