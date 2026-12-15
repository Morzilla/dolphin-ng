/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef NGSETTINGSPAGE_H
#define NGSETTINGSPAGE_H

#include "settings/settingspagebase.h"

#include <QHash>
#include <QList>
#include <functional>

class KColorButton;
class KUrlRequester;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QButtonGroup;
class DolphinFontRequester;
class QListWidget;
class QFormLayout;
class QSlider;
class QSpinBox;
class QWidget;
class QStackedWidget;
class NgSettingsPreview;
class NgTileRow;

/**
 * dolphin-ng: settings of the fork (sidebar glass, list look). They are stored in dolphinrc,
 * group DolphinNG; a DOLPHIN_NG_* environment variable overrides the matching entry.
 * Applying them takes effect at once: ngSettingsInvalidate() tells every part of the window.
 */
class NgSettingsPage : public SettingsPageBase
{
    Q_OBJECT

public:
    explicit NgSettingsPage(QWidget *parent);
    ~NgSettingsPage() override;

    void applySettings() override;
    void restoreDefaults() override;

    // the sections of the page (Getting started, Sidebar, ...), for what opens the page on one of them
    int sectionCount() const;
    void showSection(int index);
    QString sectionName(int index) const; // a short name for file names: inizio, barra, ...
    int sectionHeight(int index) const; // the height its content asks for
    void scrollSection(int index, qreal fraction); // 0: its top, 1: its foot

private:
    void loadSettings();
    void applyPreset(const QString &name); // classic | soft | glass: changes the choices of the look only, applied with the dialog
    void updateHiddenOperations(); // the count beside "Show hidden operations again"
    QListWidget *m_nav = nullptr; // the sections, listed as Breeze NG's settings list their pages
    QWidget *m_backdropSection = nullptr; // what the image and the gradient are made of: shown with those backdrops
    void updateDependencies(); // show only the rows the chosen backdrop uses
    void showOption(QWidget *option, bool shown); // an option with everything that belongs to it (its heading, its form row)
    void updatePreview(); // the miniature follows the page
    NgSettingsPreview *m_preview;
    QStackedWidget *m_pages;
    NgTileRow *m_sideRow; // plain panel, or glass over one of three backdrops
    QHash<QWidget *, QList<QWidget *>> m_parts; // a hidden value and the row of what drives it
    QList<std::pair<QWidget *, QWidget *>> m_proxies; // a hidden value and the tiles or segments that drive it
    QList<std::function<void()>> m_syncs;

    // sidebar
    QCheckBox *m_glassPanel;
    QComboBox *m_backdrop;
    QComboBox *m_rim;
    QComboBox *m_devices;
    QCheckBox *m_sidebarCard = nullptr; // an opaque card in place of the glass (SIDEBAR=card)
    QComboBox *m_themeButtons = nullptr; // the window's buttons drawn by the decoration's theme (THEME_BUTTONS: automatic | on | off)
    QCheckBox *m_infoHover = nullptr; // the Information panel follows the item under the pointer (INFO_HOVER=on)
    QCheckBox *m_infoClassic = nullptr; // Dolphin's own Information panel (INFO=classic)
    QComboBox *m_startAt = nullptr; // Dolphin's "Show on startup": the folders and tabs of last time, or the home folder
    QCheckBox *m_macButtons = nullptr; // the window's buttons at the left, as on macOS (TITLE_BUTTONS=left)
    QCheckBox *m_barNames = nullptr; // the sort bar's new folder and split buttons with their names (BAR_NAMES, off: icons)
    QCheckBox *m_restoreSelection = nullptr; // with them, the files that were selected (RESTORE_SELECTION, off by default)
    QComboBox *m_tabsPlace = nullptr; // where the tabs are (TABS): in the title bar, above the location bar, above the files
    QListWidget *m_sectionOrder; // the sidebar's sections, dragged into their order; the checks show or hide them
    void fillSectionOrder(const QStringList &order, bool pinned, bool filters, bool disks); // the disk boxes at the foot of the panel, or above the pinned items and the filters // disks and partitions: NG boxes at the foot of the panel | a classic section | hidden
    QWidget *m_deviceList; // one box per disk or partition: unticked, it is hidden (the places' own hiding)
    QList<std::pair<QString, QCheckBox *>> m_deviceBoxes; // device udi, its box
    void fillDevices();
    QCheckBox *m_sidebarFilters;
    QCheckBox *m_panelsFlush = nullptr; // the panels against the window's edges (PANELS_EDGE=flush)
    QCheckBox *m_sidebarPinned;
    QCheckBox *m_recentLocations = nullptr; // "Recent Locations" among the places (RECENT_LOCATIONS)
    QCheckBox *m_recentClosed = nullptr; // in the recent view, operations closed until clicked (RECENT_GROUPS=closed)
    QComboBox *m_recentLook = nullptr; // "Recent Files" as cards by day, or in the item view (RECENT_LOOK=classic)
    bool m_hasRecent = false; // the ng-recent component is installed
    QCheckBox *m_showOpened = nullptr; // ng-recent: list the files that were only opened too (list.conf, ShowOpened)
    QCheckBox *m_onlyProblems = nullptr; // ng-recent's tray icon only when something is wrong (status.conf, OnlyProblems)
    QLabel *m_hiddenOperations = nullptr;
    QPushButton *m_showHiddenOperations = nullptr;
    QCheckBox *m_recentLegacy = nullptr; // "Recent Files" stays the desktop's own list (RECENT_LEGACY)
    QCheckBox *m_sectionsFollow = nullptr; // the sections below the places right after the list (SIDEBAR_FOLLOW)
    QCheckBox *m_folderContentDate;
    // sidebar: picture
    KUrlRequester *m_image;
    QSlider *m_glass;
    QSlider *m_blur;
    QSlider *m_liveBlur; // the compositor's own blur strength, for the live backdrop
    QCheckBox *m_motion;
    // sidebar: animated gradient
    QComboBox *m_lavaStyle;
    QSlider *m_lavaSize;
    QComboBox *m_lavaColours;
    QWidget *m_lavaColourRow;
    KColorButton *m_lavaColour[3];
    // sidebar: shared by the gradient and the moving picture
    QSlider *m_lavaSpeed;
    // list
    QCheckBox *m_twoLines;
    QComboBox *m_rows;
    QComboBox *m_mark;
    QComboBox *m_sigla;
    QCheckBox *m_icons;
    QCheckBox *m_ago;
    QCheckBox *m_rowDates;
    QCheckBox *m_rowWash; // the colour of the type fading into the row
    QCheckBox *m_detailsCompact = nullptr; // DETAILS_DENSITY=compact
    QCheckBox *m_detailsTiles = nullptr; // DETAILS_LOOK=tiles
    QSlider *m_colGap = nullptr; // COLGAP, pixels between the columns of the Details view
    QCheckBox *m_folderTint = nullptr; // FOLDER_TINT (off: folders keep their own colour)
    QCheckBox *m_rowActions = nullptr; // ROW_ACTIONS (hide: no quick actions on the row under the pointer)
    QCheckBox *m_selectCheck = nullptr; // SELECT_CHECK=show
    QComboBox *m_groupsFolders = nullptr; // GROUPS_FOLDERS: with the files | first
    QCheckBox *m_hoverPreview;
    QCheckBox *m_folderSizes;
    QSpinBox *m_hoverDelay;
    QCheckBox *m_float;
    QCheckBox *m_dialogQuick; // Dialog NG (the open/save window of every application): its own quick preview
    QSpinBox *m_dialogDelay;
    QComboBox *m_dialogSize; // small | medium | large
    QCheckBox *m_dialogGlass = nullptr; // Dialog NG: its sidebar of glass (dialog-ngrc [Sidebar] Glass)
    // icons view
    QCheckBox *m_tiles;
    QCheckBox *m_perFolder = nullptr; // every folder remembers its own view (Dolphin's GlobalViewProps, the other way round)
    // cards view
    QComboBox *m_cards;
    QComboBox *m_cardsFit;
    QComboBox *m_cardsInfo;
    QComboBox *m_cardsMark;
    QComboBox *m_cardsBadge; // the type and size badge on the band of a Tessera: solid or glass
    QComboBox *m_activitySize = nullptr; // ACTIVITY_SIZE: the capsule of work in progress on cards
    QCheckBox *m_cardsPeek = nullptr; // CARDS_PEEK=show: small folders list their first entries
    QCheckBox *m_cardsLightbox = nullptr; // CARDS_LIGHTBOX (off: the eye on a picture opens the preview card, not the full screen view)
    DolphinFontRequester *m_cardsFont = nullptr; // the font of the cards view (dolphinrc [CardsMode])
    // advanced
    QCheckBox *m_itemCache = nullptr; // ITEM_CACHE (off), read at start
    QCheckBox *m_liveResize = nullptr; // LIVE_RESIZE (off), read at start
    QSlider *m_glassDark = nullptr, *m_glassLight = nullptr, *m_frost = nullptr, *m_smoke = nullptr; // GLASS_DARK, GLASS_LIGHT, FROST, SMOKE
    QCheckBox *m_quickView;
    QSpinBox *m_quickDelay;
    QComboBox *m_quickSide;
};

#endif
