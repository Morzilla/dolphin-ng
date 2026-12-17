# Dolphin NG

A fork of [Dolphin](https://apps.kde.org/dolphin/), KDE's file manager, that rethinks how users interact with their files: cards
and drawn rows that tell what a file is at a glance, quick filters, groups that follow the sorting, actions one
click away, and work in progress shown on the files themselves. It is based on Dolphin 26.08.1 and changes how
things are shown and clicked; file operations are Dolphin's own. It installs into your home folder, next to your
distribution's Dolphin, and replaces nothing.

![Dolphin NG in Breeze NG's Aurora Glass: Tessera cards, two pinned items first, the glass sidebar with pinned items, filters and disks](ng/screenshots/readme/hero.png)

With Breeze NG's **Aurora Glass** look, in the dark and in the light colour scheme (here four cards selected:
neighbours share one outline):

| Dark | Light |
|---|---|
| <img src="ng/screenshots/readme/aurora-dark.png" width="420" alt="Dolphin NG, Aurora Glass, dark"> | <img src="ng/screenshots/readme/aurora-light.png" width="420" alt="Dolphin NG, Aurora Glass, light"> |

**Fedora 44 and 45: there are ready-made packages on COPR**, no building needed:

```
sudo dnf copr enable morzilla/desktop-ng
sudo dnf install dolphin-ng breeze-ng
```

Log out and in again afterwards. The same repository has the rest of the NG desktop: `breeze-ng`, `dolphin-ng`, `dialog-ng`, `neoline-icons` ([project page](https://copr.fedorainfracloud.org/coprs/morzilla/desktop-ng/)).

**Kubuntu 26.04: there are packages in a PPA too**:

```
sudo add-apt-repository ppa:mori-daniele/desktop-ng
sudo apt install dolphin-ng breeze-ng
```

The same PPA has `breeze-ng`, `dolphin-ng`, `dialog-ng`, `neoline-icons`, `ng-recent` and `ng-fsevents` ([project page](https://launchpad.net/~mori-daniele/+archive/ubuntu/desktop-ng)).

**Try it with the graphical installer: [how it works and how to run it](https://github.com/Morzilla/breeze-ng/blob/ng/NG.md#everything-at-once).**
It sets up Dolphin NG and lets you pick the other parts of the NG desktop (the Breeze NG style, the NeoLine icons,
Dialog NG) and the look to start from:

```sh
bash <(curl -fsSL https://raw.githubusercontent.com/Morzilla/breeze-ng/ng/ng/install-gui.sh)
```

Dolphin NG alone, from the terminal:

```sh
curl -fsSL https://raw.githubusercontent.com/Morzilla/dolphin-ng/ng/ng/install.sh | bash
```

Everything is built from source into your home folder, next to the stock applications; nothing is replaced, and
it can be removed the same way. A longer tour, with every setting: **[FEATURES.md](FEATURES.md)**.

## At a glance

- **[Cards](#cards)**: a view mode of its own, in three looks (Tessera, Scheda, Dossier).
- **[Drawn rows](#drawn-rows)**: the details view without icons: every row carries a drawing of its file.
- **[A bar for sorting, filters and groups](#the-bar)**: one click to sort, filter by kind of file, group.
- **[Groups that follow the sorting](#groups)**: by date, by size (KB, MB, GB, TB), by name, by type.
- **[Work in progress on the files](#work-in-progress-on-the-files)**: copies and conversions show on the file they concern.
- **[The pipeline](#the-pipeline)**: one view of every operation on your files, running and done.
- **[Pinned to the top](#pinned-to-the-top)**: files and folders that stay first, whatever the sorting.
- **[Quick actions](#quick-actions)**: resize, convert, extract, transcribe… from the card, and your own commands.
- **[A glass sidebar](#the-sidebar)**: the whole left side of the window, sections in the order you choose, filters by
  kind, pinned items, disks and phones as boxes.
- **[Tabs in the title bar](#the-window)**: the sidebar button and the tabs where a title bar would be.
- **[Folder sizes that are remembered](#folder-sizes)**: no recounting every time a folder opens.
- **[The same in every app's file dialog](#dialog-ng)**: Dialog NG, the Open/Save window in this look.

## Cards

A fourth view mode (Ctrl+4, or the Cards button in the bar). Every item is a card with its details, in a grid
that follows the window. A click on the button goes to the next look:

- **Tessera**: the picture on top. A file without a preview gets a drawing of what it holds (a page, a sheet, lines
  of code, a waveform); a folder shows its first pictures, how many items it holds and its size.
- **Scheda**: the picture on the left, everything in three lines; the compact one. Its picture is a tile, the
  preview cropped to fill it or the drawing of the kind, with a **glass band** at its foot that carries the type
  as a pill in the colour of the kind and the size. The second line tells what the file holds (pages, words,
  megapixels, lines…) in place of the name of its kind, which the band already gives, and the icon of the program
  that opens the file stands at the card's bottom right, giving way to the quick actions. Folders keep their
  drawing.
- **Dossier**: the file's identity card: pages and words, size in pixels, duration, where it was downloaded from,
  its tags and rating.

Folders wear the accent colour (a well-known folder of the home its own colour), so they stand out from files.

| Tessera | Scheda | Dossier |
|---|---|---|
| <img src="ng/screenshots/readme/cards-tessera.png" width="300" alt="Tessera cards"> | <img src="ng/screenshots/readme/cards-scheda.png" width="300" alt="Scheda cards with the glass band: the type as a pill and the size at the foot of the picture, what the file holds on the second line, the program that opens it at the corner"> | <img src="ng/screenshots/readme/cards-dossier.png" width="230" alt="A Dossier card"> |

The glass band is how a new installation shows type and size (`CARDS_BADGE=band`, NG settings → Cards → Type and
size of the file → Glass band). The band is the Scheda's: a Tessera reads the value as "In the drawing", type and
size written on the page, the box, the folder, as it was by default, and any other choice of that section gives
the Scheda that drawing back. An installation that already stores a choice there keeps it.

<img src="ng/screenshots/features/scheda-band.png" width="720" alt="A folder as Scheda cards with the glass band, dark Aurora look, Italian desktop: pills with CSV, PY, JPG, PNG, PDF and the sizes on the band, '1 pagina' or '6000×3750 23 megapix…' on the second line, the program's icon at the bottom right of each file's card">

Selected cards share one outline, with a check on each:

<img src="ng/screenshots/readme/selection.png" width="560" alt="Three selected cards">

## Drawn rows

The details view without icons and without column headers: each row starts with the card's drawing of its file
(the folder with its item count, the page with its type and size), the second line says the kind in words, and
the end of the row the dates. Narrow windows drop the dates first.

**Columns**: the Columns button in the bar puts the attributes you choose in columns after the name, under a header
(dates, size, type, owner, permissions, tags, rating…). A click on a column's name sorts by it, dragging moves or
widens it; like the rest of the view, the choice is remembered per folder.

<img src="ng/screenshots/readme/rows.png" width="640" alt="Drawn rows">

## The bar

Above the files: sort (by name, size, type, date modified or created) and, right beside it, the groups that follow
it; then the view and its look, and the filters by kind of file with how many there are. Each button says the current choice; in a narrow window the
sorting folds into one button.

<img src="ng/screenshots/readme/bar.png" width="560" alt="The bar: sort, cards, filters, groups">

## Groups

Titles between the items, chosen in the Groups menu:

- **Like the sorting (dynamic)**: the groups follow whatever the folder is sorted by: periods by date, letters by
  name, kinds by type, and sizes by order of magnitude: under 1 KB, KB, MB, GB, TB.
- **Folders with the files**: each folder goes to the group of its own size or date, like a file (Dolphin's
  "folders first" is one option away, in the Groups menu and in NG settings → Rows → Folders).
- **Pinned**: pinned items have a group of their own, first.

<img src="ng/screenshots/readme/groups.png" width="640" alt="Sorted by size, dynamic groups: MB, KB">

## Work in progress on the files

Copies, moves, deletions and the quick actions show on the file they concern: a ring with the percentage over
the card, the row filling up in the rows view. A file being made from another one (a transcription, an extracted
folder, a converted copy) stands right after it in one tinted bubble while the work runs, "On its way…". Quick
actions also show in Plasma's notifications and keep running when Dolphin NG is closed.

<img src="ng/screenshots/readme/work.png" width="640" alt="Work in progress next to the files it comes from">

## The pipeline

Everything that is done to your files goes through one place. The **Jobs** button in the title bar shows how many
operations are running; it opens the **Jobs tab**, a single view of the whole pipeline:

- **At work**: every quick action that is running or waiting, as a card with the file, what it is making, how far it
  is, a button to stop it and one to show the file in its folder.
- **History**: every operation that ended, on a line of time, the last first: quick actions, copies, moves,
  deletions and downloads seen arriving, each with the file, where it went or what it made, and how long it took.
  Grouped by day or by action; the search field next to the location bar looks through it.

The pipeline is **shared**: every Dolphin NG window and process sees the same operations, also the ones another
window started, and a quick action keeps running (and stays in the list) when its window is closed. A file made
by an action remembers where it came from: its card says "from talk.ogg · Transcribe".

Quick actions run in parallel, or one at a time as a queue (Configure › NG › Quick actions).

<img src="ng/screenshots/features/pipeline-jobs.png" width="720" alt="The Jobs tab: two conversions at work, then the history by day">

## Pinned to the top

The pushpin in the quick actions, right-click → Pin to the Top, or Ctrl+Alt+P keep files and folders first in
their folder, whatever the sorting. The mark travels with the file (an extended attribute), the sidebar lists the
pinned items, and grouped views give them a group of their own.

<img src="ng/screenshots/readme/pinned.png" width="380" alt="Three pinned items first, whatever the sorting">

## Quick actions

On hover, a card shows a small pill of actions for its kind of file: resize an image, a GIF to MP4, extract an
archive, a PDF to images or text, transcribe audio and video (with whisper.cpp, on your computer), convert audio
and video, open with the next application, cut, copy, pin. A settings page reorders them, switches them off, and
adds your own: a command (with `{file}`, `{name}`, `{dir}`… and a menu of choices), a KDE service menu, or an
application.

<img src="ng/screenshots/features/actions-editor.png" width="420" alt="The quick actions editor">

## The sidebar

- **Glass**: the places on a card over the desktop's blur (or a blurred wallpaper, an animated gradient, or a
  plain panel).
- **Sections in any order**: pinned items, filters and disks are dragged into their order in the settings;
  above the places they stay at the top, below them at the foot (or, with one setting, right after the places),
  and the places scroll in between.
- **Disks**: every disk and partition as a box with its usage; an unmounted one is dashed and a click mounts it.
  Phones through KDE Connect and other devices get a box too, which opens them.
  The classic Devices section is one setting away, and each disk can be hidden.
- **One button**: the button at the top left of the window hides and shows the whole sidebar (F9 too).
- **Opaque looks**: with Breeze NG Soft or Grey the sidebar is an opaque card, white on a light scheme. "An opaque
  card in place of the glass" (NG settings → Sidebar, `SIDEBAR=card`) asks for that card in place of the real
  desktop blur with any look.

<img src="ng/screenshots/readme/sidebar.png" width="220" alt="The glass sidebar: places, recent, disks, filters">

## The window

The window has no title bar of its own: the sidebar button, the tabs and the window's buttons make the top row,
and the sidebar takes the whole left side of the window, with back, forward and up between it and the location bar.
NG settings → Window and tabs puts the tabs back above the location bar (under the system's title bar) or above
the files, as in Dolphin. The same section has the window's buttons on the left, the buttons drawn as the window
decoration's theme draws them (automatic, always or never), and what the Information panel follows.

## Recent Files

With [ng-recent](https://github.com/Morzilla/ng-recent) installed, "Recent Files" is the story of what happened
lately, not only what an application opened: one card per file with what happened to it, the application that did
it, its size and the time, under the day it happened. Things done in one go (an archive unpacked, a
synchronisation) are one card that opens in place on its files, with what can be done about it underneath: open
the folder, hide the operation, always leave that folder out.

The bar has, in place of sorting and view, what to see: **Everything**, **Created**, **Modified**, **Opened**
(each on or off, they add up) and the kinds of file the list holds. What was done by things that work on their
own (a synchronisation, an updater) is a list apart, "Automatic" among the sidebar's filters. With the
[ng-fsevents](https://github.com/Morzilla/ng-fsevents) service the list has what programs changed anywhere in the
home, and which program.

An operation shows its first four files from the start, so that what changed is in sight at a glance;
`RECENT_GROUPS=closed` keeps each one line until it is clicked.

The bar stays on one line: where the window is too narrow for every word, the kinds of file go into the menu of
the other kinds. A right click on a file can leave its type out for good ("Always leave this type of file out"),
on a folder or an operation the folder; both add a line to the service's exclusions.

### The panel beside the list

With nothing selected, the Information panel does not say "a folder, modified today": it is the way around the
list.

| Dark | Light |
|---|---|
| <img src="ng/screenshots/readme/recent-panel.png" width="420" alt="Recent Files with its panel, dark: a calendar of the month, the day chosen, the projects one was working on"> | <img src="ng/screenshots/readme/recent-panel-light.png" width="420" alt="The same on a light desktop"> |

- **A calendar** of the month: each day is as full of colour as it is of changes, with their number under it.
  A click on a day takes the list there, gliding; a day nothing happened on cannot be clicked. Under it, the day
  chosen: how many files, how many of them new, in which projects mostly.
- **You were working on**: the projects of the latest days (the nearest git repository above a file, else its
  folder), the one touched last first, each with its last files. A click on the card narrows the list to that
  project, shown whole, and the card stays lit until a second click; a click on a file opens it; the mark that
  comes with the pointer opens the folder.
- **The files you came back to most**, in the last seven days, with how many times (changes less than a minute
  apart are one time).

<img src="ng/screenshots/readme/recent-panel-detail.png" width="760" alt="The panel alone, from its top and scrolled down, dark and light: calendar, day, projects, the files one came back to">

The figures come from the [ng-fsevents](https://github.com/Morzilla/ng-fsevents) service together with the list:
the service knows every file it saw change since it runs and counts how often each was worked on, the list also
has what the dates of the files tell. Without the service the calendar and the projects still work, from the
list alone, and the files one came back to are not shown.

Settings (Configure › NG › Recent Files, or `dolphinrc [DolphinNG]`): `RECENT_LOOK=classic` shows the list in the
item view, `RECENT_GROUPS=closed` keeps an operation one line until it is clicked, `RECENT_LEGACY=1` brings KDE's
own "Recent Files" back, `RECENT_LOCATIONS=1` its "Recent Locations". The same section has what ng-recent and
ng-fsevents keep in files of their own, as their tray icon's options do: list also the files that were only
opened, show the hidden operations again, the three lists of the service (left out, only these, recorded all the
same; each opens in the editor) and the tray icon only when something is wrong. The section shows these only with
the components installed.

## Folder sizes

When Dolphin shows folder sizes, Dolphin NG keeps them across folders and restarts. A known size shows at once;
it is checked again quietly in the background and only changes if it differs, and copies or deletions made by
KDE applications update the folders above them.

## Dialog NG

[Dialog NG](https://github.com/Morzilla/dialog-ng) gives the Open/Save window of every KDE app (and of Firefox,
Chrome and Flatpak apps through the portal) the same look: the same drawings and rows, a quick preview on hover,
filters with their counts, groups, the items pinned here, and the glass sidebar.

<img src="https://raw.githubusercontent.com/Morzilla/dialog-ng/main/screenshots/dialog.png" width="560" alt="Dialog NG, the Open/Save window">

## Install

The easiest way is the **graphical installer** of the NG desktop: pick the parts (Dolphin NG alone, or with the
Breeze NG style, the NeoLine icons, Dialog NG and Recent Files), pick a look, and watch it build. Everything goes
into your home folder, next to the stock Dolphin, and **Uninstall** on its first page removes it again. What each
page and each part does: [Breeze NG → The graphical installer](https://github.com/Morzilla/breeze-ng/blob/ng/NG.md#the-graphical-installer).

<img src="https://raw.githubusercontent.com/Morzilla/breeze-ng/ng/ng/screenshots/installer-welcome.png" width="400" alt="The graphical installer: welcome page with a gallery of what gets installed"> <img src="https://raw.githubusercontent.com/Morzilla/breeze-ng/ng/ng/screenshots/installer-parts.png" width="400" alt="The graphical installer: the parts to install, as tiles">

```sh
bash <(curl -fsSL https://raw.githubusercontent.com/Morzilla/breeze-ng/ng/ng/install-gui.sh)
```

### Dolphin NG alone, from the terminal

The script downloads the source, installs the build dependencies, builds, and installs into
`~/.local/dolphin-ng`, next to your distribution's Dolphin:

```sh
curl -fsSL https://raw.githubusercontent.com/Morzilla/dolphin-ng/ng/ng/install.sh | bash
```

or, once the sources are downloaded (it keeps them in `~/.local/src/dolphin-ng`), `~/.local/src/dolphin-ng/ng/install.sh`. It adds a "Dolphin NG" entry to the application menu and a `dolphin-ng`
command. Options: `--no-deps`, `--prefix DIR`, `--uninstall` (and `--no-theme` / `--apply-theme` for the optional
[Motto-Neo theme](ng/theme/README.md)). Running it again updates.

It knows dnf (Fedora), apt (Debian, Ubuntu), pacman (Arch) and zypper (openSUSE), and installs the build
dependencies by name, so no source repositories need to be enabled. Tested from a fresh install, as a normal user
with sudo, in November 2026: Fedora 44, Arch, openSUSE Tumbleweed, Debian sid and Ubuntu 26.10; only Fedora is used
every day. Dolphin 26.08.1 needs KDE Frameworks 6.23 and Qt 6.4 or newer, so older releases (Debian stable,
Ubuntu LTS) cannot build it yet. To build by hand: install Dolphin's build
dependencies, then `~/.local/src/dolphin-ng/ng/build.sh` and `~/.local/src/dolphin-ng/ng/dolphin-ng --new-window`.

## Settings

Everything is on a page called **NG** in Dolphin's settings, drawn in the look of Breeze NG's own settings window:
a list of sections with a sketch of the window under it, each section a page of sheets with a title, each option
a row with its name and what it does on the left and its control on the right (a switch, a few names to pick
from, a slider that says its value, tiles that draw each choice). The quick actions have a page of their own.

| Section | What is there |
|---|---|
| **Getting started** | Three looks to start from (Classic, Soft, Glass), whether every folder remembers its own view, what a new start shows, a button to Breeze NG's settings |
| **Sidebar** | Backdrop of the panel (plain, blurred image, animated gradient, real desktop blur) and how much shows through, its edge, an opaque card in place of the glass, the sections and their order, the disks |
| **Window and tabs** | Where the tabs are, the window's buttons (on the left, in the style of the decoration's theme), names in the bar, the Information panel (follows the mouse, Dolphin's own panel) |
| **Rows** | Two-line rows, row background, compact rows and tiles in the Details view, room between the columns, the mark of the file type, what each row shows (dates, quick actions, the check on selected items), folders (accent colour, sorting by content, sizes, where they go in groups) |
| **Cards** | The default kind, the grid, how type and size are shown (the glass band among them), the type mark, the size of the work in progress mark, small folders listing their first items, what the eye on a picture opens, the font |
| **Previews** | The quick view on hover and the preview card, and Dialog NG's own quick view, its size and its glass sidebar |
| **Recent Files** | The look of the list, what it lists, the hidden operations, the lists of the ng-fsevents service, the tray icon; only with those components installed |
| **Advanced** | What was only an environment variable or a key written by hand: keeping the items as pictures, the light redrawing while the window is resized, the veil over the sidebar's glass |

<img src="ng/screenshots/features/settings-start.png" width="420" alt="The NG settings page, section Getting started (Per iniziare, on an Italian desktop): the list of sections with the sketch of the window, the three looks with what each changes, the default view, the button to Breeze NG's settings"> <img src="ng/screenshots/features/settings-cards.png" width="420" alt="The section Cards (Tessere): tiles for the default kind, for how type and size are shown, the glass band of the Scheda among them, for the type mark and the work in progress, then switches and the font">

(The pictures are of an Italian desktop with a dark colour scheme, drawn without a compositor, so nothing shows
through the window in them.)

A look (Classic, Soft, Glass) changes only the choices listed under its tile (sidebar plain or glass, disks, filters,
rows, the Icons view's tiles, the cards' type mark); everything else on the pages stays as it is. Nothing changes
until it is applied.

Settings are stored in `dolphinrc` (group `DolphinNG`); any of them can be forced with a `DOLPHIN_NG_*` variable,
see [`ng/dolphin-ng.conf.example`](ng/dolphin-ng.conf.example), and the control of a setting held by a variable is
disabled. Dialog NG's options are written to its own `dialog-ngrc`, those of ng-recent and ng-fsevents to their
own files.

Keys that had no control and now have one:

| Key | Values | Section |
|---|---|---|
| `SIDEBAR` | `card`: an opaque card in place of the real desktop blur (`plain`: no glass) | Sidebar |
| `THEME_BUTTONS` | `on` / `off`: the title row's window buttons drawn by the window decoration's theme, or by Dolphin NG; not set: the theme's with every decoration but Breeze NG | Window and tabs |
| `INFO_HOVER` | `on`: the Information panel follows the item under the mouse | Window and tabs |
| `INFO` | `classic`: Dolphin's own Information panel | Window and tabs |
| `DETAILS_DENSITY` | `compact`: compact rows in the Details view (also in the bar's Columns menu) | Rows |
| `DETAILS_LOOK` | `tiles`: the Details view with tiles and coloured rows (also in the Columns menu) | Rows |
| `COLGAP` | room between the columns, 0 to 60 px | Rows |
| `FOLDER_TINT` | `off`: folders do not take the accent colour | Rows |
| `ROW_ACTIONS` | `hide`: no quick actions on the row under the mouse | Rows |
| `SELECT_CHECK` | `show`: a round check mark on the selected items | Rows |
| `GROUPS_FOLDERS` | `first`: in groups, folders come first instead of going with the files (also in the Groups menu) | Rows |
| `CARDS_BADGE` | `band` (default): the Scheda's glass band; also `glass`, `row`, `fold`, `center`, `inside`, or empty for the solid badge | Cards |
| `CARDS_PEEK` | `show`: small folders list their first items on the card | Cards |
| `CARDS_LIGHTBOX` | `off`: the eye on a picture opens the preview card, not the full screen view | Cards |
| `ITEM_CACHE` | `off`: every item is drawn again at every repaint, as before the items were kept as pictures (to compare; read at start) | Advanced |
| `LIVE_RESIZE` | `off`: no light redrawing of the cards while the window is resized (read at start) | Advanced |
| `FROST`, `SMOKE` | 0 to 100: the veil over the sidebar's glass, white on a light colour scheme (55) and of the window's colour on a dark one (45); not with Breeze NG Aurora | Advanced |
| `GLASS_DARK`, `GLASS_LIGHT` | 0 to 100: with the real desktop blur on X11, how dark the glass is over a dark (90) and over a light (10) backdrop | Advanced |

`THEME_BUTTONS`, `FROST`, `SMOKE`, `GLASS_DARK` and `GLASS_LIGHT` were environment variables only
(`DOLPHIN_NG_THEME_BUTTONS`…): they are now read from `dolphinrc` too, and the variable still wins. The font of the
cards view is Dolphin's own setting for that view. `DISKS_POS` is no longer written: the place of the disks is
part of the order of the sections (the key is still read while no order is stored). The "Watermark letters" row
shows with the Watermark mark only.

## State of things

- Used every day on Plasma 6.8 (Wayland), on Fedora; it was developed on X11 before that. Dark and light colour
  schemes both work; the "live" glass needs a compositor that blurs (KWin).
- The interface is in English, Italian and Russian (the Russian is new and needs a native reader). To add or correct a language: [ng/translations](ng/translations/README.md).
- File kinds and their abbreviations come from the file extension, not the MIME type.
- The filter menu is skipped in folders with more than 4000 items.
- All changes are marked with `dolphin-ng` comments in the source.

## Part of the NG desktop

- [Breeze NG](https://github.com/Morzilla/breeze-ng): the widget style and window decoration it was designed with, and the installer ([KDE Store](https://store.kde.org/p/2381557/))
- [NeoLine](https://github.com/Morzilla/neoline-icons): the outline icon theme in the screenshots ([KDE Store](https://store.kde.org/p/2381562/))
- [Aurora icons](https://github.com/Morzilla/neoline-icons#aurora-icons-new): three new icon themes drawn for Breeze NG's Aurora look (Filo, Vetro, Gemma), in the NeoLine repository and in the installer; not in the packages yet
- [Dialog NG](https://github.com/Morzilla/dialog-ng): the Open/Save window of every KDE app, in the same look
- Dolphin NG on the KDE Store: https://store.kde.org/p/2381561/

## Contributing

Issues and pull requests are welcome: bugs, ideas, mockups, translations, testing on other distributions.

## Licence

Like Dolphin: GPL-2.0-or-later, the whole fork, including the scripts in [`ng/`](ng/) ([`LICENSE`](LICENSE) holds the text). See also
[`COPYING`](COPYING) and [`LICENSES/`](LICENSES/). The theme in [`ng/theme/`](ng/theme/) derives from L4ki's Motto themes and is GPL-3.0; see its README.
