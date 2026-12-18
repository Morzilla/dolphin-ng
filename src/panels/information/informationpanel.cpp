/*
 * SPDX-FileCopyrightText: 2006-2009 Peter Penz <peter.penz19@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "informationpanel.h"

#include "informationpanelcontent.h"
#include "nginfoview.h"
#include "ngrecentoverview.h"
#include "kitemviews/kitemlistwidget.h" // ngSetting

#define HAVE_KDIRNOTIFY __has_include(<KDirNotify>)
#if HAVE_KDIRNOTIFY
#include <KDirNotify>
#endif
#include <KIO/StatJob>
#include <KJobWidgets>
#include <KLocalizedString>

#include <Baloo/FileMetaDataWidget>

#include <QApplication>
#include <QMenu>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include "dolphin_informationpanelsettings.h"

InformationPanel::InformationPanel(QWidget *parent)
    : Panel(parent)
    , m_initialized(false)
    , m_infoTimer(nullptr)
    , m_urlChangedTimer(nullptr)
    , m_resetUrlTimer(nullptr)
    , m_shownUrl()
    , m_urlCandidate()
    , m_invalidUrlCandidate()
    , m_hoveredItem()
    , m_selection()
    , m_folderStatJob(nullptr)
    , m_content(nullptr)
{
}

InformationPanel::~InformationPanel()
{
}

void InformationPanel::setSelection(const KFileItemList &selection)
{
    m_selection = selection;
    m_hoveredItem = KFileItem(); // Selection supersedes any stale hover

    if (!isVisible()) {
        return;
    }

    const int count = selection.count();
    if (count == 0) {
        if (!isEqualToShownUrl(url())) {
            m_shownUrl = url();
            showItemInfo();
        }
        m_isSelectionActive = false;
        m_infoTimer->stop();
    } else {
        if ((count == 1) && !selection.first().url().isEmpty()) {
            m_urlCandidate = selection.first().url();
        }
        m_isSelectionActive = true;
        showItemInfo();
    }
}

// dolphin-ng: does the panel follow the item under the pointer? With the NG panel its own setting, off by default: the
// panel is about the item selected (it changed at every move of the pointer, its preview loading again and again)
static bool ngShowHovered()
{
    if (ngSetting("INFO").toLower() != QLatin1String("classic")) {
        return ngSetting("INFO_HOVER").toLower() == QLatin1String("on");
    }
    return InformationPanelSettings::showHovered();
}

void InformationPanel::requestDelayedItemInfo(const KFileItem &item)
{
    if (!isVisible() || !ngShowHovered()) {
        return;
    }

    if (QApplication::mouseButtons() & Qt::LeftButton) {
        // Ignore the request of an item information when a rubberband
        // selection is ongoing.
        return;
    }

    cancelRequest();
    if (!item.isNull()) {
        m_isSelectionActive = false;
    } else {
        m_isSelectionActive = !m_selection.isEmpty();
    }

    m_hoveredItem = item;
    m_infoTimer->start();
}

bool InformationPanel::urlChanged()
{
    if (!url().isValid()) {
        return false;
    }

    if (!isVisible()) {
        return true;
    }

    cancelRequest();
    m_selection.clear();

    if (!isEqualToShownUrl(url())) {
        m_shownUrl = url();

        // Update the content with a delay. This gives
        // the directory lister the chance to show the content
        // before expensive operations are done to show
        // meta information.
        m_urlChangedTimer->start();
    }

    return true;
}

void InformationPanel::showEvent(QShowEvent *event)
{
    Panel::showEvent(event);
    if (!event->spontaneous()) {
        if (!m_initialized) {
            // do a delayed initialization so that no performance
            // penalty is given when Dolphin is started with a closed
            // Information Panel
            init();
        }

        m_shownUrl = url();
        showItemInfo();
    }
}

void InformationPanel::resizeEvent(QResizeEvent *event)
{
    if (isVisible()) {
        m_urlCandidate = m_shownUrl;
        m_infoTimer->start();
    }
    Panel::resizeEvent(event);
}

void InformationPanel::contextMenuEvent(QContextMenuEvent *event)
{
    showContextMenu(event->globalPos());
    Panel::contextMenuEvent(event);
}

void InformationPanel::showContextMenu(const QPoint &pos)
{
    QMenu popup(this);

    QAction *previewAction = popup.addAction(i18nc("@action:inmenu", "Preview"));
    previewAction->setIcon(QIcon::fromTheme(QStringLiteral("view-preview")));
    previewAction->setCheckable(true);
    previewAction->setChecked(InformationPanelSettings::previewsShown());

    QAction *previewAutoPlayAction = popup.addAction(i18nc("@action:inmenu", "Auto-Play media files"));
    previewAutoPlayAction->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-start")));
    previewAutoPlayAction->setCheckable(true);
    previewAutoPlayAction->setChecked(InformationPanelSettings::previewsAutoPlay());

    QAction *showHoveredAction = popup.addAction(i18nc("@action:inmenu", "Show item on hover"));
    showHoveredAction->setIcon(QIcon::fromTheme(QStringLiteral("followmouse")));
    showHoveredAction->setCheckable(true);
    showHoveredAction->setChecked(ngShowHovered());

    QAction *configureAction = popup.addAction(i18nc("@action:inmenu", "Configure…"));
    configureAction->setIcon(QIcon::fromTheme(QStringLiteral("configure")));
    if (m_inConfigurationMode) {
        configureAction->setEnabled(false);
    }

    QAction *dateformatAction = popup.addAction(i18nc("@action:inmenu", "Condensed Date"));
    dateformatAction->setIcon(QIcon::fromTheme(QStringLiteral("change-date-symbolic")));
    dateformatAction->setCheckable(true);
    dateformatAction->setChecked(InformationPanelSettings::dateFormat() == static_cast<int>(Baloo::DateFormats::ShortFormat));

    popup.addSeparator();
    const auto actions = customContextMenuActions();
    for (QAction *action : actions) {
        popup.addAction(action);
    }

    // Open the popup and adjust the settings for the
    // selected action.
    QAction *action = popup.exec(pos);
    if (!action) {
        return;
    }

    const bool isChecked = action->isChecked();
    if (action == previewAction) {
        InformationPanelSettings::setPreviewsShown(isChecked);
        if (m_content) {
            m_content->refreshPreview();
        }
    } else if (action == previewAutoPlayAction) {
        InformationPanelSettings::setPreviewsAutoPlay(isChecked);
        if (m_content) {
            m_content->setPreviewAutoPlay(isChecked);
        }
    } else if (action == showHoveredAction) {
        if (m_ngView) {
            setNgSetting("INFO_HOVER", isChecked ? QStringLiteral("on") : QString());
        } else {
            InformationPanelSettings::setShowHovered(isChecked);
        }
        if (!isChecked) {
            m_hoveredItem = KFileItem();
            showItemInfo();
        }
    } else if (action == configureAction) {
        if (m_content) {
            m_inConfigurationMode = true;
            m_content->configureShownProperties();
        }
    } else if (action == dateformatAction) {
        int dateFormat = static_cast<int>(isChecked ? Baloo::DateFormats::ShortFormat : Baloo::DateFormats::LongFormat);

        InformationPanelSettings::setDateFormat(dateFormat);
        if (m_content) {
            m_content->refreshMetaData();
        }
    }
}

void InformationPanel::showItemInfo()
{
    if (!isVisible()) {
        return;
    }

    cancelRequest();
    //qDebug() << "showItemInfo" << m_fileItem;

    bool canShowHoverItem = !m_isSelectionActive && !m_hoveredItem.isNull() && ngShowHovered();
    // dolphin-ng: over the list of what happened lately, with nothing selected, there is more to show than "a folder":
    // a calendar of the days, what one was working on (see NgRecentOverview)
    if (m_ngView && m_ngRecent) {
        const bool overview = url().scheme() == QLatin1String("ngrecent") && m_selection.isEmpty() && !canShowHoverItem;
        m_ngRecent->setVisible(overview);
        m_ngView->setVisible(!overview);
        if (overview) {
            m_shownUrl = url();
            m_ngRecent->refresh();
            return;
        }
    }
    if (m_selection.count() > 1 && !canShowHoverItem) {
        // The information for a selection of items should be shown
        if (m_ngView) {
            m_ngView->showItems(m_selection);
        } else {
            m_content->showItems(m_selection);
        }
        return;
    }

    // The information for exactly one item should be shown
    KFileItem item;
    if (canShowHoverItem) {
        item = m_hoveredItem;
    } else if (!m_selection.isEmpty()) {
        Q_ASSERT(m_selection.count() == 1);
        item = m_selection.first();
    }

    if (!item.isNull()) {
        m_shownUrl = item.url();
        if (m_ngView) {
            m_ngView->showItem(item);
        } else {
            m_content->showItem(item);
        }
        return;
    }

    // No item is hovered and no selection has been done: provide
    // an item for the currently shown directory.
    m_shownUrl = url();
    m_folderStatJob = KIO::stat(m_shownUrl, KIO::StatJob::SourceSide, KIO::StatDefaultDetails | KIO::StatRecursiveSize, KIO::HideProgressInfo);
    m_folderStatJob->setParent(this);
    if (m_folderStatJob->uiDelegate()) {
        KJobWidgets::setWindow(m_folderStatJob, this);
    }
    connect(m_folderStatJob, &KIO::Job::result, this, &InformationPanel::slotFolderStatFinished);
}

void InformationPanel::slotFolderStatFinished(KJob *job)
{
    m_folderStatJob = nullptr;
    const KIO::UDSEntry entry = static_cast<KIO::StatJob *>(job)->statResult();
    if (m_ngView) {
        m_ngView->showItem(KFileItem(entry, m_shownUrl));
    } else {
        m_content->showItem(KFileItem(entry, m_shownUrl));
    }
}

void InformationPanel::slotInfoTimeout()
{
    m_shownUrl = m_urlCandidate;
    m_urlCandidate.clear();
    showItemInfo();
}

void InformationPanel::reset()
{
    if (m_invalidUrlCandidate == m_shownUrl) {
        m_invalidUrlCandidate = QUrl();

        // The current URL is still invalid. Reset
        // the content to show the directory URL.
        m_selection.clear();
        m_shownUrl = url();
        showItemInfo();
    }
}

void InformationPanel::slotFileRenamed(const QString &source, const QString &dest)
{
    auto sourceUrl = QUrl::fromUserInput(source);
    if (m_shownUrl == sourceUrl) {
        auto destUrl = QUrl::fromUserInput(dest);

        if ((m_selection.count() == 1) && (m_selection[0].url() == sourceUrl)) {
            m_selection[0] = KFileItem(destUrl);
            // Implementation note: Updating the selection is only required if exactly one
            // item is selected, as the name of the item is shown. If this should change
            // in future: Before parsing the whole selection take care to test possible
            // performance bottlenecks when renaming several hundreds of files.
        }

        showItemInfo();
    }
}

void InformationPanel::slotFilesAdded(const QString &directory)
{
    if (m_shownUrl == QUrl::fromUserInput(directory)) {
        // If the 'trash' icon changes because the trash has been emptied or got filled,
        // the signal filesAdded("trash:/") will be emitted.
        requestDelayedItemInfo(KFileItem());
    }
}

void InformationPanel::slotFilesItemChanged(const KFileItemList &changedFileItems)
{
    // dolphin-ng: the type shown comes from the view's display MIME query (see NgInfoView::setMimeQuery), not from a
    // mutated KFileItem copy in the selection. In a multiple selection m_shownUrl is not the selected items, so any
    // changed item that is part of the selection (or the hovered one) refreshes the panel.
    auto affected = [&changedFileItems](const QUrl &url) {
        if (url.isEmpty()) {
            return false;
        }
        for (const KFileItem &changed : changedFileItems) {
            if (changed.url().matches(url, QUrl::StripTrailingSlash)) {
                return true;
            }
        }
        return false;
    };
    bool refresh = affected(m_shownUrl);
    if (!refresh && !m_hoveredItem.isNull()) {
        refresh = affected(m_hoveredItem.url());
    }
    if (!refresh && m_selection.count() > 1) {
        for (const KFileItem &selected : std::as_const(m_selection)) {
            if (affected(selected.url())) {
                refresh = true;
                break;
            }
        }
    }
    if (refresh) {
        showItemInfo();
    }
}

void InformationPanel::slotFilesChanged(const QStringList &files)
{
    for (const QString &fileName : files) {
        if (m_shownUrl == QUrl::fromUserInput(fileName)) {
            showItemInfo();
            break;
        }
    }
}

void InformationPanel::slotFilesRemoved(const QStringList &files)
{
    for (const QString &fileName : files) {
        if (m_shownUrl == QUrl::fromUserInput(fileName)) {
            // the currently shown item has been removed, show
            // the parent directory as fallback
            markUrlAsInvalid();
            break;
        }
    }
}

void InformationPanel::slotEnteredDirectory(const QString &directory)
{
    Q_UNUSED(directory)
}

void InformationPanel::slotLeftDirectory(const QString &directory)
{
    if (m_shownUrl == QUrl::fromUserInput(directory)) {
        // The signal 'leftDirectory' is also emitted when a media
        // has been unmounted. In this case no directory change will be
        // done in Dolphin, but the Information Panel must be updated to
        // indicate an invalid directory.
        markUrlAsInvalid();
    }
}

void InformationPanel::cancelRequest()
{
    delete m_folderStatJob;
    m_folderStatJob = nullptr;

    m_infoTimer->stop();
    m_resetUrlTimer->stop();
    // Don't reset m_urlChangedTimer. As it is assured that the timeout of m_urlChangedTimer
    // has the smallest interval (see init()), it is not possible that the exceeded timer
    // would overwrite an information provided by a selection or hovering.

    m_invalidUrlCandidate.clear();
    m_urlCandidate.clear();
}

bool InformationPanel::isEqualToShownUrl(const QUrl &url) const
{
    return m_shownUrl.matches(url, QUrl::StripTrailingSlash);
}

void InformationPanel::markUrlAsInvalid()
{
    m_invalidUrlCandidate = m_shownUrl;
    m_resetUrlTimer->start();
}

void InformationPanel::readSettings()
{
    if (m_initialized) {
        if (m_ngView) {
            m_ngView->refresh();
        } else {
            m_content->refreshPreview();
            m_content->refreshMetaData();
        }
    }
}

void InformationPanel::init()
{
    m_infoTimer = new QTimer(this);
    m_infoTimer->setInterval(300);
    m_infoTimer->setSingleShot(true);
    connect(m_infoTimer, &QTimer::timeout, this, &InformationPanel::slotInfoTimeout);

    m_urlChangedTimer = new QTimer(this);
    m_urlChangedTimer->setInterval(200);
    m_urlChangedTimer->setSingleShot(true);
    connect(m_urlChangedTimer, &QTimer::timeout, this, &InformationPanel::showItemInfo);

    m_resetUrlTimer = new QTimer(this);
    m_resetUrlTimer->setInterval(1000);
    m_resetUrlTimer->setSingleShot(true);
    connect(m_resetUrlTimer, &QTimer::timeout, this, &InformationPanel::reset);

    Q_ASSERT(m_urlChangedTimer->interval() < m_infoTimer->interval());
    Q_ASSERT(m_urlChangedTimer->interval() < m_resetUrlTimer->interval());

#if HAVE_KDIRNOTIFY
    org::kde::KDirNotify *dirNotify = new org::kde::KDirNotify(QString(), QString(), QDBusConnection::sessionBus(), this);
    connect(dirNotify, &OrgKdeKDirNotifyInterface::FileRenamed, this, &InformationPanel::slotFileRenamed);
    connect(dirNotify, &OrgKdeKDirNotifyInterface::FilesAdded, this, &InformationPanel::slotFilesAdded);
    connect(dirNotify, &OrgKdeKDirNotifyInterface::FilesChanged, this, &InformationPanel::slotFilesChanged);
    connect(dirNotify, &OrgKdeKDirNotifyInterface::FilesRemoved, this, &InformationPanel::slotFilesRemoved);
    connect(dirNotify, &OrgKdeKDirNotifyInterface::enteredDirectory, this, &InformationPanel::slotEnteredDirectory);
    connect(dirNotify, &OrgKdeKDirNotifyInterface::leftDirectory, this, &InformationPanel::slotLeftDirectory);
#endif

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    if (ngSetting("INFO").toLower() != QLatin1String("classic")) {
        // dolphin-ng: the panel drawn again (see NgInfoView); "classic" keeps Dolphin's own
        m_content = nullptr;
        m_ngView = new NgInfoView(this);
        connect(m_ngView, &NgInfoView::urlActivated, this, &InformationPanel::urlActivated);
        connect(m_ngView, &NgInfoView::quickActionRequested, this, &InformationPanel::ngQuickActionRequested);
        connect(m_ngView, &NgInfoView::pinRequested, this, &InformationPanel::ngPinRequested);
        connect(m_ngView, &NgInfoView::lightboxRequested, this, &InformationPanel::ngLightboxRequested);
        connect(m_ngView, &NgInfoView::selectRequested, this, &InformationPanel::ngSelectRequested);
        if (m_ngPinnedQuery) {
            m_ngView->setPinnedQuery(m_ngPinnedQuery);
        }
        if (m_ngMimeQuery) {
            m_ngView->setMimeQuery(m_ngMimeQuery);
        }
        layout->addWidget(m_ngView);
        m_ngRecent = new NgRecentOverview(this);
        m_ngRecent->hide();
        connect(m_ngRecent, &NgRecentOverview::folderRequested, this, &InformationPanel::urlActivated);
        layout->addWidget(m_ngRecent);
        m_initialized = true;
        return;
    }
    m_content = new InformationPanelContent(this);
    connect(m_content, &InformationPanelContent::urlActivated, this, &InformationPanel::urlActivated);
    connect(m_content, &InformationPanelContent::configurationFinished, this, [this]() {
        m_inConfigurationMode = false;
    });
    connect(m_content, &InformationPanelContent::contextMenuRequested, this, &InformationPanel::showContextMenu);

    layout->addWidget(m_content);

    m_initialized = true;
}

void InformationPanel::ngSetPinnedQuery(std::function<bool(const KFileItemList &)> query)
{
    m_ngPinnedQuery = std::move(query);
    if (m_ngView) {
        m_ngView->setPinnedQuery(m_ngPinnedQuery);
    }
}

void InformationPanel::ngSetMimeQuery(std::function<QString(const KFileItem &)> query)
{
    m_ngMimeQuery = std::move(query);
    if (m_ngView) {
        m_ngView->setMimeQuery(m_ngMimeQuery);
    }
}

#include "moc_informationpanel.cpp"
