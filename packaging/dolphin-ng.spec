# SPDX-License-Identifier: GPL-2.0-or-later
%global commit      d08291ef82f646cf42bf88b59760064ddfdf4f39
%global shortcommit %(c=%{commit}; echo ${c:0:7})
%global snapdate    202612291614
# installed apart from the system, next to Fedora's own Dolphin
%global ngprefix    /opt/ng/dolphin-ng
# its programs find its libraries through an RPATH to /opt/ng/dolphin-ng: on purpose, since they have the same names
# as Fedora's Dolphin libraries and must not be put on the system's library path
%global __brp_check_rpaths %{nil}

# The program uses a private header of Qt, so the package requires the Qt minor version it was built with. When a Fedora
# moves to a new one, the same sources are built again with the macro qtbuilt set to ".qt6.12" before this spec, which gives
# a newer package (ng-testpc/qt-rebuild-check.sh does it). It must be a fixed text: a value read from the build root
# changes the source package's name between mock's two passes and the build fails.

Name:           dolphin-ng
Version:        26.08.1^%{snapdate}git%{shortcommit}
Release:        2%{?qtbuilt}%{?dist}
Summary:        A fork of Dolphin that rethinks how you work with your files
License:        GPL-2.0-or-later
URL:            https://github.com/Morzilla/dolphin-ng
Source0:        %{url}/archive/%{commit}/dolphin-ng-%{shortcommit}.tar.gz

BuildRequires:  cmake
BuildRequires:  extra-cmake-modules
BuildRequires:  gcc-c++
BuildRequires:  gettext
BuildRequires:  qt6-qtbase-private-devel
BuildRequires:  cmake(Qt6Core)
BuildRequires:  cmake(Qt6Concurrent)
BuildRequires:  cmake(Qt6DBus)
BuildRequires:  cmake(Qt6Gui)
BuildRequires:  cmake(Qt6Multimedia)
BuildRequires:  cmake(Qt6MultimediaWidgets)
BuildRequires:  cmake(Qt6Qml)
BuildRequires:  cmake(Qt6Quick)
BuildRequires:  cmake(Qt6Widgets)
BuildRequires:  cmake(KF6Baloo)
BuildRequires:  cmake(KF6BalooWidgets)
BuildRequires:  cmake(KF6Bookmarks)
BuildRequires:  cmake(KF6Codecs)
BuildRequires:  cmake(KF6ColorScheme)
BuildRequires:  cmake(KF6Completion)
BuildRequires:  cmake(KF6Config)
BuildRequires:  cmake(KF6CoreAddons)
BuildRequires:  cmake(KF6Crash)
BuildRequires:  cmake(KF6DBusAddons)
BuildRequires:  cmake(KF6DocTools)
BuildRequires:  cmake(KF6FileMetaData)
BuildRequires:  cmake(KF6GuiAddons)
BuildRequires:  cmake(KF6I18n)
BuildRequires:  cmake(KF6IconThemes)
BuildRequires:  cmake(KF6KCMUtils)
BuildRequires:  cmake(KF6KIO)
BuildRequires:  cmake(KF6NewStuff)
BuildRequires:  cmake(KF6Notifications)
BuildRequires:  cmake(KF6Parts)
BuildRequires:  cmake(KF6Solid)
BuildRequires:  cmake(KF6TextWidgets)
BuildRequires:  cmake(KF6UserFeedback)
BuildRequires:  cmake(KF6WidgetsAddons)
BuildRequires:  cmake(KF6WindowSystem)
BuildRequires:  cmake(packagekitqt6)

# what the quick actions call (resize and convert images, audio and video, PDF pages and text)
Recommends:     ImageMagick
# "Recent Files" as what happened to the files, not only what was opened
Recommends:     ng-recent
Recommends:     ffmpeg-free
Recommends:     poppler-utils
# ng-job shows quick actions in Plasma's notifications
Recommends:     python3-gobject

%description
Dolphin NG is a fork of KDE's Dolphin that rethinks how you work with your
files: cards and drawn rows that tell what a file is at a glance, quick filters
by kind of file, groups that follow the sorting, quick actions one click away,
and work in progress shown on the files themselves.

It installs under %{ngprefix}, next to Fedora's Dolphin, which stays the
default file manager: start it as "Dolphin NG" from the menu, or with the
dolphin-ng command.

%prep
%autosetup -n dolphin-ng-%{commit}

%build
%set_build_flags
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX=%{ngprefix} \
      -DBUILD_TESTING=OFF -DKDE_INSTALL_USE_QT_SYS_PATHS=OFF -DDOLPHIN_NG_COMMIT="%{shortcommit} %{snapdate}"
cmake --build build -j%{?_smp_build_ncpus}

%install
DESTDIR=%{buildroot} cmake --install build
# the launcher sets the paths of the private prefix; the command, the helpers of the quick actions, the menu entry
install -Dm755 ng/dolphin-ng %{buildroot}%{ngprefix}/bin/dolphin-ng-launch
install -Dm755 ng/ng-job %{buildroot}%{ngprefix}/bin/ng-job
install -Dm755 ng/ng-transcribe %{buildroot}%{ngprefix}/bin/ng-transcribe
mkdir -p %{buildroot}%{_bindir}
printf '#!/bin/sh\nDOLPHIN_NG_PREFIX=%s exec %s/bin/dolphin-ng-launch "$@"\n' %{ngprefix} %{ngprefix} > %{buildroot}%{_bindir}/dolphin-ng
chmod 755 %{buildroot}%{_bindir}/dolphin-ng
ln -s %{ngprefix}/bin/ng-job %{buildroot}%{_bindir}/ng-job
ln -s %{ngprefix}/bin/ng-transcribe %{buildroot}%{_bindir}/ng-transcribe
# the NG toolbar (New Folder, Up, Root): found in the prefix's data folder, which the launcher puts first
install -Dm644 ng/dolphinui.rc.example %{buildroot}%{ngprefix}/share/kxmlgui5/dolphin/dolphinui.rc
install -Dm644 ng/icons/dolphin-ng.svg %{buildroot}%{_datadir}/icons/hicolor/scalable/apps/dolphinng.svg
mkdir -p %{buildroot}%{_datadir}/applications
cat > %{buildroot}%{_datadir}/applications/dolphin-ng.desktop <<EOT
[Desktop Entry]
Type=Application
Name=Dolphin NG
GenericName=File Manager
Comment=A fork of Dolphin with cards, quick filters and quick actions
Exec=%{_bindir}/dolphin-ng %u
Icon=dolphinng
Terminal=false
Categories=Qt;KDE;System;FileTools;FileManager;
MimeType=inode/directory;
EOT

%post
# on the first install only: say how to open it (Fedora's Dolphin stays the default file manager)
if [ "$1" -eq 1 ]; then
    echo
    echo "Dolphin NG is installed next to Dolphin. Open it with:  dolphin-ng"
    echo "or from the application menu: Dolphin NG."
    echo
fi

%files
%license LICENSE COPYING
%doc NG.md FEATURES.md
%dir /opt/ng
%{ngprefix}
%{_bindir}/dolphin-ng
%{_bindir}/ng-job
%{_bindir}/ng-transcribe
%{_datadir}/applications/dolphin-ng.desktop
%{_datadir}/icons/hicolor/scalable/apps/dolphinng.svg

%changelog
* Tue Dec 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612291614gitd08291e-1
- The kinds of card have English names too: Tile and Card

* Sat Dec 26 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612262330gitc148483-1
- Quick actions never write over a file that is there: what they make takes its name when it is finished
- Work that fails is told, in the notification and in the history
- Going back selects the folder one comes from; reloading keeps the selection
- Cards and previews: less work in the window's thread, what is in sight is read first

* Sun Dec 20 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612201720gitd3b3f64-1
- Copies minimised out of their notification become a pill in the title row
- Own dialogs for a file that is already there and for deleting for good (the delete button red with Aurora)
- Sort bar: a paste button while files wait in the clipboard
- Kind pills in the kind's own colour; a folder keeps its size while it is counted again
- Panels in relief or tinted with Breeze NG's "Panels and menus" setting; Places selection in the accent gradient
- No crash when two pictures are read at once (exiv2)

* Thu Dec 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612171914git235dd57-1
- New window, pop out and detach tab start the program that is running (code-warlord-dev)
- Split view: the whole button is one toggle, its menu on the right click (code-warlord-dev)

* Thu Dec 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612171521git76dd80b-1
- Recent files: the program's name from ng-recent's own field, whatever the language
- The calendar's month in its own form

* Thu Dec 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612171325git0b26110-1
- The NG texts can be translated: po/<language>/dolphin-ng.po; a first Russian translation
- The settings' switches follow Breeze NG's small controls

* Thu Dec 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612171124git340bb22-1
- A + button after the last tab (code-warlord-dev)
- Title bar: only Close on niri and Hyprland (code-warlord-dev)
- A crash when the zoom widget is not in a menu (vasaan2k)

* Wed Dec 16 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612161921git7b9629c-1
- Settings: the chosen segment's label is read on the accent

* Tue Dec 15 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612151737git33fe751-1
- Card view: a glass band with the type and the size, what the file holds and the program that opens it; the default for new installations
- NG settings in sections, in the look of Breeze NG's settings, with a shortcut to them
- The preview under the pointer follows it, fades in and may leave the window

* Fri Dec 04 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612041236gitd7f0ed4-1
- Recent Files: the icon of its type for a file without a preview; a fresh list shown once, not at each operation's answer; the calendar counts what the list shows
- Preview panel: the pinned button in the full accent on Aurora

* Thu Dec 03 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612032106git726e654-1
- Aurora's default opacities follow Breeze NG's presets by scheme
- The text's shadow judged on the airier glass where the theme has it

* Thu Dec 03 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612031843git8b2dc48-1
- The open button's sheet is painted by Breeze NG: one colour, tinge and grain for a menu and its button
- Menus: 20 % of the accent, a grain a little stronger than the windows'

* Thu Dec 03 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612031504git5973914-1
- The bar's buttons and their menus open as one movement

* Thu Dec 03 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612031353git4db6e54-1
- Aurora, light: the open button's edge as dark as its menu's

* Thu Dec 03 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612031308git876494d-1
- Aurora: the button of an open menu takes the menu's tinge of the accent

* Thu Dec 03 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612031154giteb17993-1
- Title row tabs: the current tab's pill coincides with the ends of the track

* Wed Dec 02 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612021824gitede80ff-1
- Aurora: the windows' glass is 40 % by default, the panels' veil 5 %

* Wed Dec 02 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612021819gitc1654c1-1
- Aurora: the windows' glass is 25 % by default, the panels' veil 4 %

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612012330git0d2e80c-1
- Dark Aurora: the open button's edge as dark as its menu's

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612012022gitb99bd3e-1
- Light schemes: the open button's edge in the menu's own ink

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612012016git49e57dd-1
- The button of an open menu has the menu's edge

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612011949gitbe82b73-1
- The button of an open menu is solid and grained as its menu

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612011947git42f3ecc-1
- The button of an open menu is solid, as its menu now is

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612011913git77ab0bd-1
- The button of an open menu as dense as its menu (90 % at least)

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612011809git75466b2-1
- The button of an open menu is as see-through as its menu with the default menu opacity

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202612011725git76ad551-1
- The button of an open menu takes the look as soon as it is detected (a solid block beside Aurora's glass menu on a fresh setup)

* Tue Dec 01 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611301639git541f793-1
- Folders are counted again when something changes deep inside them (with ng-fsevents)

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611301428git348ade1-1
- Sidebar: the disk's bar turns red when the disk is nearly full

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611301342git42fe6a1-1
- Recent Files panel: project cards to click, calendar merged with the list, days with nothing not clickable, text shadow on glass
- Recent Files: filter bar on one line, menu of its button's colour

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611301012gita4a2f6e-1
- The task manager of Plasma 6.8 shows Dolphin NG's windows as Dolphin NG's: the program is installed and started as dolphin-ng
- Recent Files: the information panel shows a calendar of the days, what one was working on and the files one came back to; a click on a day takes the list there
- Dates on cards and rows say which they are with a drawing (pencil, plus, clock)
- Recent Files: Always leave this type of file out in the context menu; review fixes

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611292157git9aec6c9-1
- Recent Files: a view of its own that tells what happened to the files, things done in one go as one line that opens, filters by event, by who did it and by kind
- Faster scrolling and start; the zoom of the details view enlarges the rows
- The sidebar scrolls to the place shown; the disk of a /home partition opens the home folder
- The task manager shows Dolphin NG's icon (it is named dolphinng now)
- Recommends ng-recent

* Thu Nov 26 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611261359gitd97811a-1
- The pipeline: a Jobs button and a Jobs tab with what is at work, the queue and the history of quick actions, copies, moves, deletions and downloads, shared by every window
- A file made by a quick action says where it comes from, on its card and in the information panel
- Quick actions: Exec field codes in custom commands; one at a time as an option
- Work in progress shown in every Dolphin NG window

* Tue Nov 24 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611241328git812dca0-1
- Sort bar: the menu button centred in a narrow window
- Details: the pin of a pinned row in the middle of the row

* Mon Nov 23 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611232011git6a80156-1
- Root as an icon inside the location bar: the Root button leaves the tool bar

* Mon Nov 23 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611231855git1fd97a9-1
- Details view: columns over the drawn rows, per folder, comfortable or compact, plain by default
- View button: one list of views (cards, list, Details, icons)
- Location bar always visible; the search becomes a lens in a narrow window
- Title bar: the window decoration's own buttons, macOS-style option, even margins
- Sidebar easier to resize and grows back with the window; panels against the window's edges as an option
- Readability on glass and dark schemes; the accent's tinge on Aurora Light
- Opens its windows in its own instance only (wrong icon in the task manager)

* Mon Nov 23 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611231116gitd91a1e7-1
- Title bar: only the window buttons of KWin's Titlebar Buttons layout, in its order (#12)
- Side panels easier to resize: a wider hold on the edge with the view
- Sort bar: New Folder and Split as icons (an option shows the names), Stash off old saved tool bars
- Stock Breeze: window gradient, cardless panels, one style for the location row; tags as ribbons and pills; Information panel with the name on top and a ring for folder contents

* Sun Nov 22 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611221342gitdfe1cdd-1
- Fix a crash after saving the tool bar configuration (#10)
- Information panel: a band per kind of file over the preview, videos play inside it, PDF pages turn, folders list their first items
- Tags: ribbons on folders, pills on files, tags inside folders
- NG settings: what a start shows, without last time's selection

* Fri Nov 20 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611201541gitc0d9301-1
- Information panel redrawn: facts over the preview, zoom with the wheel, tags and rating editable
- Tags shown on the cards in their colours
- A light glass on light schemes; a wider sidebar on a first start
- The Information panel also with older Baloo Widgets

* Fri Nov 20 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611200931gitf7d8747-1
- Stock Dolphin no longer shows Dolphin NG's icon in the task manager; window titles say Dolphin NG

* Thu Nov 19 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611191315git4bf8460-1
- The sidebar keeps its width with "Remember open tabs"
- Help > About shows the Dolphin NG commit

* Thu Nov 19 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611191214git1c477ba-1
- The sidebar's text shadow painted with the text: smooth scrolling, no sideways jitter

* Thu Nov 19 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611191157git65f730d-1
- Text shadow on glass: sidebar, cards, rows, location bar, search field
- Hold the star: use this folder's view for all folders
- The hamburger menu joins its button; no stuck highlight in the location bar
- No dark line in the sidebar's fade

* Thu Nov 19 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611190929gitb6e5cec-1
- Its own window state: the sidebar keeps its width next to stock Dolphin
- Without blur the live sidebar shows the blurred wallpaper
- The Icons view's tiles setting named as such

* Wed Nov 18 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611181841gitfca4bba-1
- Tabs in the title bar as pills, with any widget style
- Pills and section titles in the plain sidebar too; back, forward and up with round ends
- Sort pill: the selected segment inside the pill
- Closing the last tab closes the window

* Wed Nov 18 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611181715gite4a84c3-1
- Flat folders: the tab is drawn on every system (it was lost on some, leaving a fin)

* Wed Nov 18 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611181546git61885af-1
- A Content column: pages, words, duration or pixels with their unit, read from the file (no Baloo needed)
- A folder with its own cover (folder.jpg, cover.jpg...) shows it on its card
- The sidebar button level with the tabs; the compact sort button lined up with the navigation
- Dossier: the facts whole, in a smaller type when long

* Wed Nov 18 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611181138git2b1d3bc-1
- The quick actions page: its preview pill follows the scheme
- What is selected or on wears the accent in every look (sidebar, cards, the bar), text and icons white or black on it
- "Sort by" under the back arrow; an open menu's button the colour of its menu

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611172030git3fc537a-1
- Folders in the accent colour; archives drawn as pages; groups beside the sorting
- Round corners and a lower title row; the search field's gap; an opaque sidebar card in the opaque looks

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611171717git31db29a-1
- Tabs in the title bar by default, the sidebar button before them; a setting for it
- The sidebar takes the whole left side of the window

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611171519gite570ee4-1
- Columns menu: the general attributes, then a submenu per kind
- First start: the sidebar opens at a usable width; the Folders panel is a tree again

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611171241gitc9e44d5-1
- An icon of its own: a folder with a dolphin's fin
- Sidebar: free space bars of disk rows on the glass card, sections that can follow the places, boxes for phones (KDE Connect)

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611171037git405b32b-1
- Drawn rows with columns: the attributes you choose after the name
- Cards with the type as background: every folder shows its mark

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611170959git2e9b1ed-1
- Drawn rows with expandable folders; the glass sidebar without a blur effect

* Tue Nov 17 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611170915git626dd6f-1
- Search field height, Breeze NG's opacities only in Breeze NG's settings

* Mon Nov 16 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611161901git67317d4-1
- Per-folder views, sidebar opacity, window opacity in the settings, scheme changes at once

* Mon Nov 16 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611161521gitb8d2951-1
- Cards: the words that stand out in a muted tone of the accent

* Mon Nov 16 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611161428git5f3e6ff-1
- Sort bar stays on one line when narrow

* Mon Nov 16 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611161405gitc241bab-1
- Aurora light, accent folders, tabs in the title bar, Breeze NG settings button

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141326git8c34db9-1
- Breeze NG Aurora: the whole window, file views and sidebar are glass

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141256gite56cd00-1
- Under Breeze NG Aurora the whole window is a sheet of glass

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141227git2a92cd3-1
- List, Icons and Classic icons in the menu of the cards button

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141225git17878f7-1
- No stray line where selected cards meet; smaller eject glyph in the disk boxes

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141217git78ab3b1-1
- The bar follows a change of theme while Dolphin is open

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141153git543c404-1
- Live blur sidebar less see-through under a light colour scheme

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141104git7bc41d1-2
- At the first install, say how to open it

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141104git7bc41d1-1
- The same room around every menu arrow in the bar

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141020gitba4fa3f-1
- Settings dialog no longer makes the main window's children native

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611141004gitdd933e3-1
- No native siblings: the sidebar stays in the window that carries its blur

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611140955git18500d5-1
- The window is translucent from the start, never switched on an open window

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^202611140945git3900dd7-1
- Live blur asked again on a new native window
- Snapshot versions carry the time of the commit, so builds of the same day sort right

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^20261114git5957c2b-1
- Default look: Cards view (Scheda), sidebar over the desktop blur

* Sat Nov 14 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 26.08.1^20261114gitfb17636-1
- First package
