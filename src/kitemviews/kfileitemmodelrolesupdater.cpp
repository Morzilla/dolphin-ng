/*
 * SPDX-FileCopyrightText: 2011 Peter Penz <peter.penz19@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kfileitemmodelrolesupdater.h"

#include "dolphindebug.h"
#include "kfileitemmodel.h"
#include "kitemlistwidget.h" // dolphin-ng: ngMimeIconName/ngMimeComment/ngContentTypeWins (what the shown type says)
#include "private/kdirectorycontentscounter.h"
#include "private/kpixmapmodifier.h"
#include "private/ngfacts.h"

#include <KConfig>
#include <KConfigGroup>
#include <KIO/ListJob>
#include <KIO/PreviewJob>
#include <KIconLoader>
#include <KIconUtils>
#include <KJobWidgets>
#include <KOverlayIconPlugin>
#include <KPluginMetaData>
#include <KSharedConfig>

#include "dolphin_contentdisplaysettings.h"

#if HAVE_BALOO
#include "private/kbaloorolesprovider.h"
#include <Baloo/File>
#include <Baloo/FileMonitor>
#endif

#include <QApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPainter>
#include <QPluginLoader>
#include <QScopedValueRollback>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QSet>
#include <QTimer>
#include <chrono>

using namespace std::chrono_literals;

// #define KFILEITEMMODELROLESUPDATER_DEBUG

namespace
{
// Maximum time in ms that the KFileItemModelRolesUpdater
// may perform a blocking operation
const int MaxBlockTimeout = 200;

// If the number of items is smaller than ResolveAllItemsLimit,
// the roles of all items will be resolved.
const int ResolveAllItemsLimit = 500;

// Not only the visible area, but up to ReadAheadPages before and after
// this area will be resolved.
const int ReadAheadPages = 5;
}

KFileItemModelRolesUpdater::KFileItemModelRolesUpdater(KFileItemModel *model, QObject *parent)
    : QObject(parent)
    , m_state(Idle)
    , m_previewChangedDuringPausing(false)
    , m_iconSizeChangedDuringPausing(false)
    , m_rolesChangedDuringPausing(false)
    , m_previewShown(false)
    , m_enlargeSmallPreviews(true)
    , m_clearPreviews(false)
    , m_finishedItems()
    , m_model(model)
    , m_iconSize()
    , m_devicePixelRatio(1.0)
    , m_firstVisibleIndex(0)
    , m_lastVisibleIndex(-1)
    , m_maximumVisibleItems(50)
    , m_roles()
    , m_resolvableRoles()
    , m_enabledPlugins()
    , m_pendingSortRoleItems()
    , m_pendingIndexes()
    , m_pendingPreviewItems()
    , m_previewJob()
    , m_hoverSequenceItem()
    , m_hoverSequenceIndex(0)
    , m_hoverSequencePreviewJob(nullptr)
    , m_hoverSequenceNumSuccessiveFailures(0)
    , m_recentlyChangedItemsTimer(nullptr)
    , m_recentlyChangedItems()
    , m_changedItems()
    , m_directoryContentsCounter(nullptr)
#if HAVE_BALOO
    , m_balooFileMonitor(nullptr)
#endif
{
    Q_ASSERT(model);

    const KConfigGroup globalConfig(KSharedConfig::openConfig(), QStringLiteral("PreviewSettings"));
    m_enabledPlugins = globalConfig.readEntry("Plugins", KIO::PreviewJob::defaultPlugins());

    connect(m_model, &KFileItemModel::itemsInserted, this, &KFileItemModelRolesUpdater::slotItemsInserted);
    connect(m_model, &KFileItemModel::itemsRemoved, this, &KFileItemModelRolesUpdater::slotItemsRemoved);
    connect(m_model, &KFileItemModel::itemsChanged, this, &KFileItemModelRolesUpdater::slotItemsChanged);
    connect(m_model, &KFileItemModel::itemsMoved, this, &KFileItemModelRolesUpdater::slotItemsMoved);
    connect(m_model, &KFileItemModel::sortRoleChanged, this, &KFileItemModelRolesUpdater::slotSortRoleChanged);

    // Use a timer to prevent that each call of slotItemsChanged() results in a synchronous
    // resolving of the roles. Postpone the resolving until no update has been done for 100 ms.
    m_recentlyChangedItemsTimer = new QTimer(this);
    m_recentlyChangedItemsTimer->setInterval(100ms);
    m_recentlyChangedItemsTimer->setSingleShot(true);
    connect(m_recentlyChangedItemsTimer, &QTimer::timeout, this, &KFileItemModelRolesUpdater::resolveRecentlyChangedItems);

    m_resolvableRoles.insert("size");
    m_resolvableRoles.insert("type");
    m_resolvableRoles.insert("isExpandable");
    m_resolvableRoles.insert("ngContent");
    // dolphin-ng: the "Content" column, filled in when the file has been read (in the background, by NgFacts)
    connect(NgFacts::instance(), &NgFacts::ready, this, [this](const QString &path) {
        if (!m_roles.contains("ngContent")) {
            return;
        }
        const int index = m_model->index(QUrl::fromLocalFile(path));
        if (index >= 0) {
            QHash<QByteArray, QVariant> data;
            ngContentData(m_model->fileItem(index), m_model->ngDisplayMime(index), &data);
            setModelData(index, data);
        }
    });
    // dolphin-ng: the type found in a file's contents (a name can hide it): the item takes it, so that the badge,
    // the icon, the Type column, the quick actions and the facts all agree with what the file holds
    connect(NgContentType::instance(), &NgContentType::found, this, &KFileItemModelRolesUpdater::ngContentTypeFound);
    // invalidation/dropped/failed requests reach every interested model after the current turn, so a refresh in a
    // filtered-out view cannot silently leave another view's item on its name-based type
    connect(NgContentType::instance(), &NgContentType::retry, this, &KFileItemModelRolesUpdater::ngContentTypeRetry, Qt::QueuedConnection);
#if HAVE_BALOO
    m_resolvableRoles += KBalooRolesProvider::instance().roles();
#endif

    m_directoryContentsCounter = new KDirectoryContentsCounter(m_model, this);
    connect(m_directoryContentsCounter, &KDirectoryContentsCounter::result, this, &KFileItemModelRolesUpdater::slotDirectoryContentsCountReceived);
    // dolphin-ng: the newest modification inside a folder, so that sorting by date can count what is in it
    connect(m_directoryContentsCounter, &KDirectoryContentsCounter::newestModified, this, [this](const QString &path, qint64 secs) {
        const int index = m_model->index(QUrl::fromLocalFile(path));
        if (index >= 0 && m_model->data(index).value("ngNewest").toLongLong() != secs) {
            QHash<QByteArray, QVariant> data;
            data.insert("ngNewest", QVariant::fromValue<qlonglong>(secs));
            setModelData(index, data);
        }
    });

    m_ngAskedAt = QDateTime::currentSecsSinceEpoch();
    m_ngChangesTimer = new QTimer(this);
    m_ngChangesTimer->setInterval(5000);
    connect(m_ngChangesTimer, &QTimer::timeout, this, &KFileItemModelRolesUpdater::ngAskWhatChanged);
    m_ngChangesTimer->start();

    const auto plugins = KPluginMetaData::findPlugins(QStringLiteral("kf6/overlayicon"), {}, KPluginMetaData::AllowEmptyMetaData);
    for (const KPluginMetaData &data : plugins) {
        auto instance = QPluginLoader(data.fileName()).instance();
        auto plugin = qobject_cast<KOverlayIconPlugin *>(instance);
        if (plugin) {
            m_overlayIconsPlugin.append(plugin);
            connect(plugin, &KOverlayIconPlugin::overlaysChanged, this, &KFileItemModelRolesUpdater::slotOverlaysChanged);
        } else {
            // not our/valid plugin, so delete the created object
            delete instance;
        }
    }
}

KFileItemModelRolesUpdater::~KFileItemModelRolesUpdater()
{
    killPreviewJob();
}

void KFileItemModelRolesUpdater::setIconSize(const QSize &size)
{
    if (size != m_iconSize) {
        m_iconSize = size;
        if (m_state == Paused) {
            m_iconSizeChangedDuringPausing = true;
        } else if (m_previewShown) {
            // An icon size change requires the regenerating of
            // all previews
            m_finishedItems.clear();
            startUpdating();
        }
    }
}

QSize KFileItemModelRolesUpdater::iconSize() const
{
    return m_iconSize;
}

void KFileItemModelRolesUpdater::setDevicePixelRatio(qreal devicePixelRatio)
{
    if (m_devicePixelRatio != devicePixelRatio) {
        m_devicePixelRatio = devicePixelRatio;
        if (m_state == Paused) {
            m_iconSizeChangedDuringPausing = true;
        } else if (m_previewShown) {
            // A dpr change requires the regenerating of all previews.
            m_finishedItems.clear();
            startUpdating();
        }
    }
}

qreal KFileItemModelRolesUpdater::devicePixelRatio() const
{
    return m_devicePixelRatio;
}

void KFileItemModelRolesUpdater::setVisibleIndexRange(int index, int count)
{
    if (index < 0) {
        index = 0;
    }
    if (count < 0) {
        count = 0;
    }

    if (index == m_firstVisibleIndex && count == m_lastVisibleIndex - m_firstVisibleIndex + 1) {
        // The range has not been changed
        return;
    }

    m_firstVisibleIndex = index;
    m_lastVisibleIndex = qMin(index + count - 1, m_model->count() - 1);

    startUpdating();
}

void KFileItemModelRolesUpdater::setMaximumVisibleItems(int count)
{
    m_maximumVisibleItems = count;
}

void KFileItemModelRolesUpdater::setPreviewsShown(bool show)
{
    if (show == m_previewShown) {
        return;
    }

    m_previewShown = show;
    if (!show) {
        m_clearPreviews = true;
    }

    updateAllPreviews();
}

bool KFileItemModelRolesUpdater::previewsShown() const
{
    return m_previewShown;
}

void KFileItemModelRolesUpdater::setEnlargeSmallPreviews(bool enlarge)
{
    if (enlarge != m_enlargeSmallPreviews) {
        m_enlargeSmallPreviews = enlarge;
        if (m_previewShown) {
            updateAllPreviews();
        }
    }
}

bool KFileItemModelRolesUpdater::enlargeSmallPreviews() const
{
    return m_enlargeSmallPreviews;
}

void KFileItemModelRolesUpdater::setEnabledPlugins(const QStringList &list)
{
    if (m_enabledPlugins != list) {
        m_enabledPlugins = list;
        if (m_previewShown) {
            updateAllPreviews();
        }
    }
}

void KFileItemModelRolesUpdater::setPaused(bool paused)
{
    if (paused == (m_state == Paused)) {
        return;
    }

    if (paused) {
        m_state = Paused;
        killPreviewJob();
    } else {
        const bool updatePreviews = (m_iconSizeChangedDuringPausing && m_previewShown) || m_previewChangedDuringPausing;
        const bool resolveAll = updatePreviews || m_rolesChangedDuringPausing;
        if (resolveAll) {
            m_finishedItems.clear();
        }

        m_iconSizeChangedDuringPausing = false;
        m_previewChangedDuringPausing = false;
        m_rolesChangedDuringPausing = false;

        if (!m_pendingSortRoleItems.isEmpty()) {
            m_state = ResolvingSortRole;
            resolveNextSortRole();
        } else {
            m_state = Idle;
        }

        startUpdating();
    }
}

void KFileItemModelRolesUpdater::setRoles(const QSet<QByteArray> &roles)
{
    if (m_roles != roles) {
        const QSet<QByteArray> addedRoles = roles - m_roles;
        for (const QByteArray &role : addedRoles) {
            if (m_resolvableRoles.contains(role)) {
                m_finishedItems.clear();
                break;
            }
        }

        m_roles = roles;

#if HAVE_BALOO
        // Check whether there is at least one role that must be resolved
        // with the help of Baloo. If this is the case, a (quite expensive)
        // resolving will be done in KFileItemModelRolesUpdater::rolesData() and
        // the role gets watched for changes.
        const KBalooRolesProvider &rolesProvider = KBalooRolesProvider::instance();
        bool hasBalooRole = false;
        QSetIterator<QByteArray> it(roles);
        while (it.hasNext()) {
            const QByteArray &role = it.next();
            if (rolesProvider.roles().contains(role)) {
                hasBalooRole = true;
                break;
            }
        }

        if (hasBalooRole && m_balooConfig.fileIndexingEnabled() && !m_balooFileMonitor) {
            m_balooFileMonitor = new Baloo::FileMonitor(this);
            connect(m_balooFileMonitor, &Baloo::FileMonitor::fileMetaDataChanged, this, &KFileItemModelRolesUpdater::applyChangedBalooRoles);
        } else if (!hasBalooRole && m_balooFileMonitor) {
            delete m_balooFileMonitor;
            m_balooFileMonitor = nullptr;
        }
#endif

        if (m_state == Paused) {
            m_rolesChangedDuringPausing = true;
        } else {
            startUpdating();
        }
    }
}

QSet<QByteArray> KFileItemModelRolesUpdater::roles() const
{
    return m_roles;
}

bool KFileItemModelRolesUpdater::isPaused() const
{
    return m_state == Paused;
}

QStringList KFileItemModelRolesUpdater::enabledPlugins() const
{
    return m_enabledPlugins;
}

void KFileItemModelRolesUpdater::setHoverSequenceState(const QUrl &itemUrl, int seqIdx)
{
    const KFileItem item = m_model->fileItem(itemUrl);

    if (item != m_hoverSequenceItem) {
        killHoverSequencePreviewJob();
    }

    m_hoverSequenceItem = item;
    m_hoverSequenceIndex = seqIdx;

    if (!m_previewShown) {
        return;
    }

    m_hoverSequenceNumSuccessiveFailures = 0;

    loadNextHoverSequencePreview();
}

void KFileItemModelRolesUpdater::slotItemsInserted(const KItemRangeList &itemRanges)
{
    QElapsedTimer timer;
    timer.start();

    // Determine the sort role synchronously for as many items as possible.
    if (m_resolvableRoles.contains(m_model->sortRole())) {
        QList<QUrl> dirsWithAddedItems;

        int insertedCount = 0;
        for (const KItemRange &range : itemRanges) {
            const int lastIndex = insertedCount + range.index + range.count - 1;
            for (int i = insertedCount + range.index; i <= lastIndex; ++i) {
                const auto fileItem = m_model->fileItem(i);
                const auto fileItemParentFolderUrl = fileItem.url().adjusted(QUrl::RemoveFilename);
                if (!dirsWithAddedItems.contains(fileItemParentFolderUrl)) {
                    dirsWithAddedItems.append(fileItemParentFolderUrl);
                }
                if (timer.elapsed() < MaxBlockTimeout) {
                    applySortRole(i);
                } else {
                    m_pendingSortRoleItems.insert(fileItem);
                }
            }
            insertedCount += range.count;
        }

        recountDirectoryItems(dirsWithAddedItems);

        applySortProgressToModel();

        // If there are still items whose sort role is unknown, check if the
        // asynchronous determination of the sort role is already in progress,
        // and start it if that is not the case.
        if (!m_pendingSortRoleItems.isEmpty() && m_state != ResolvingSortRole) {
            killPreviewJob();
            m_state = ResolvingSortRole;
            resolveNextSortRole();
        }
    }

    startUpdating();
}

void KFileItemModelRolesUpdater::slotItemsRemoved(const KItemRangeList &itemRanges)
{
    Q_UNUSED(itemRanges)

    const bool allItemsRemoved = (m_model->count() == 0);

#if HAVE_BALOO
    if (m_balooFileMonitor) {
        // Don't let the FileWatcher watch for removed items
        if (allItemsRemoved) {
            m_balooFileMonitor->clear();
        } else {
            QStringList newFileList;
            const QStringList oldFileList = m_balooFileMonitor->files();
            for (const QString &file : oldFileList) {
                if (m_model->index(QUrl::fromLocalFile(file)) >= 0) {
                    newFileList.append(file);
                }
            }
            m_balooFileMonitor->setFiles(newFileList);
        }
    }
#endif

    if (allItemsRemoved) {
        m_state = Idle;

        m_finishedItems.clear();
        m_pendingSortRoleItems.clear();
        m_pendingIndexes.clear();
        m_pendingPreviewItems.clear();
        m_recentlyChangedItems.clear();
        m_recentlyChangedItemsTimer->stop();
        m_changedItems.clear();
        m_hoverSequenceLoadedItems.clear();

        killPreviewJob();
        if (!m_model->showDirectoriesOnly()) {
            m_directoryContentsCounter->stopWorker();
        }
    } else {
        QList<QUrl> dirsWithDeletedItems;
        // Only remove the items from m_finishedItems. They will be removed
        // from the other sets later on.
        QSet<KFileItem>::iterator it = m_finishedItems.begin();
        while (it != m_finishedItems.end()) {
            if (m_model->index(*it) < 0) {
                // Get the folder path of the file.
                const auto folderUrl = it->url().adjusted(QUrl::RemoveFilename);
                if (!dirsWithDeletedItems.contains(folderUrl)) {
                    dirsWithDeletedItems.append(folderUrl);
                }
                it = m_finishedItems.erase(it);
            } else {
                ++it;
            }
        }

        recountDirectoryItems(dirsWithDeletedItems);

        // Removed items won't have hover previews loaded anymore.
        for (const KItemRange &itemRange : itemRanges) {
            int index = itemRange.index;
            for (int count = itemRange.count; count > 0; --count) {
                const KFileItem item = m_model->fileItem(index);
                m_hoverSequenceLoadedItems.remove(item);
                ++index;
            }
        }

        // The visible items might have changed.
        startUpdating();
    }
}

void KFileItemModelRolesUpdater::slotItemsMoved(KItemRange itemRange, const QList<int> &movedToIndexes)
{
    Q_UNUSED(itemRange)
    Q_UNUSED(movedToIndexes)

    // The visible items might have changed.
    startUpdating();
}

void KFileItemModelRolesUpdater::slotItemsChanged(const KItemRangeList &itemRanges, const QSet<QByteArray> &roles)
{
    Q_UNUSED(roles)

    // Ignore changes this updater applied itself through setModelData(); they
    // are already resolved and must not trigger another round of resolving.
    if (m_applyingChangesToModel) {
        return;
    }

    // Find out if slotItemsChanged() has been done recently. If that is the
    // case, resolving the roles is postponed until a timer has exceeded
    // to prevent expensive repeated updates if files are updated frequently.
    const bool itemsChangedRecently = m_recentlyChangedItemsTimer->isActive();

    QSet<KFileItem> &targetSet = itemsChangedRecently ? m_recentlyChangedItems : m_changedItems;

    for (const KItemRange &itemRange : itemRanges) {
        int index = itemRange.index;
        for (int count = itemRange.count; count > 0; --count) {
            const KFileItem item = m_model->fileItem(index);
            targetSet.insert(item);
            ++index;
        }
    }

    m_recentlyChangedItemsTimer->start();

    if (!itemsChangedRecently) {
        updateChangedItems();
    }
}

void KFileItemModelRolesUpdater::slotSortRoleChanged(const QByteArray &current, const QByteArray &previous)
{
    Q_UNUSED(current)
    Q_UNUSED(previous)

    if (m_resolvableRoles.contains(current)) {
        m_pendingSortRoleItems.clear();
        m_finishedItems.clear();

        const int count = m_model->count();
        QElapsedTimer timer;
        timer.start();

        // Determine the sort role synchronously for as many items as possible.
        for (int index = 0; index < count; ++index) {
            if (timer.elapsed() < MaxBlockTimeout) {
                applySortRole(index);
            } else {
                m_pendingSortRoleItems.insert(m_model->fileItem(index));
            }
        }

        applySortProgressToModel();

        if (!m_pendingSortRoleItems.isEmpty()) {
            // Trigger the asynchronous determination of the sort role.
            killPreviewJob();
            m_state = ResolvingSortRole;
            resolveNextSortRole();
        }
    } else {
        m_state = Idle;
        m_pendingSortRoleItems.clear();
        applySortProgressToModel();
    }
}

void KFileItemModelRolesUpdater::slotGotPreview(const KFileItem &item, const QPixmap &pixmap)
{
    if (m_state != PreviewJobRunning) {
        return;
    }

    m_changedItems.remove(item);

    const int index = m_model->index(item);
    if (index < 0) {
        return;
    }

    QHash<QByteArray, QVariant> data = rolesData(item, index);
    data.insert("iconPixmap", transformPreviewPixmap(pixmap));
    data.insert("supportsSequencing", m_previewJob->handlesSequences());

    setModelData(index, data);
    Q_EMIT previewJobFinished(); // For unit testing

    applyResolvedRoles(index, ResolveAll, item);
    m_finishedItems.insert(item);
}

void KFileItemModelRolesUpdater::slotPreviewFailed(const KFileItem &item)
{
    if (m_state != PreviewJobRunning) {
        return;
    }

    m_changedItems.remove(item);

    const int index = m_model->index(item);
    if (index >= 0) {
        QHash<QByteArray, QVariant> data;
        data.insert("iconPixmap", QPixmap());

        setModelData(index, data);

        applyResolvedRoles(index, ResolveAll, item);
        m_finishedItems.insert(item);
    }
}

void KFileItemModelRolesUpdater::slotPreviewJobFinished()
{
    m_previewJob = nullptr;

    if (m_state != PreviewJobRunning) {
        return;
    }

    m_state = Idle;

    if (!m_pendingPreviewItems.isEmpty()) {
        startPreviewJob();
    } else {
        if (!m_changedItems.isEmpty()) {
            updateChangedItems();
        }
    }
}

void KFileItemModelRolesUpdater::slotHoverSequenceGotPreview(const KFileItem &item, const QPixmap &pixmap)
{
    const int index = m_model->index(item);
    if (index < 0) {
        return;
    }

    QHash<QByteArray, QVariant> data = m_model->data(index);
    QVector<QPixmap> pixmaps = data["hoverSequencePixmaps"].value<QVector<QPixmap>>();
    const int loadedIndex = pixmaps.size();

    float wap = m_hoverSequencePreviewJob->sequenceIndexWraparoundPoint();
    if (!m_hoverSequencePreviewJob->handlesSequences()) {
        wap = 1.0f;
    }
    if (wap >= 0.0f) {
        data["hoverSequenceWraparoundPoint"] = wap;
        setModelData(index, data);
    }

    // For hover sequence previews we never load index 0, because that's just the regular preview
    // in "iconPixmap". But that means we'll load index 1 even for thumbnailers that don't support
    // sequences, in which case we can just throw away the preview because it's the same as for
    // index 0. Unfortunately we can't find it out earlier :(
    if (wap < 0.0f || loadedIndex < static_cast<int>(wap)) {
        // Add the preview to the model data

        const QPixmap scaledPixmap = transformPreviewPixmap(pixmap);

        pixmaps.append(scaledPixmap);
        data["hoverSequencePixmaps"] = QVariant::fromValue(pixmaps);

        setModelData(index, data);

        const auto loadedIt = std::find(m_hoverSequenceLoadedItems.begin(), m_hoverSequenceLoadedItems.end(), item);
        if (loadedIt == m_hoverSequenceLoadedItems.end()) {
            m_hoverSequenceLoadedItems.push_back(item);
            trimHoverSequenceLoadedItems();
        }
    }

    m_hoverSequenceNumSuccessiveFailures = 0;
}

void KFileItemModelRolesUpdater::slotHoverSequencePreviewFailed(const KFileItem &item)
{
    const int index = m_model->index(item);
    if (index < 0) {
        return;
    }

    static const int numRetries = 2;

    QHash<QByteArray, QVariant> data = m_model->data(index);
    QVector<QPixmap> pixmaps = data["hoverSequencePixmaps"].value<QVector<QPixmap>>();

    qCDebug(DolphinDebug).nospace() << "Failed to generate hover sequence preview #" << pixmaps.size() << " for file " << item.url().toString() << " (attempt "
                                    << (m_hoverSequenceNumSuccessiveFailures + 1) << "/" << (numRetries + 1) << ")";

    if (m_hoverSequenceNumSuccessiveFailures >= numRetries) {
        // Give up and simply duplicate the previous sequence image (if any)

        pixmaps.append(pixmaps.empty() ? QPixmap() : pixmaps.last());
        data["hoverSequencePixmaps"] = QVariant::fromValue(pixmaps);

        if (!data.contains("hoverSequenceWraparoundPoint")) {
            // hoverSequenceWraparoundPoint is only available when PreviewJob succeeds, so unless
            // it has previously succeeded, it's best to assume that it just doesn't handle
            // sequences instead of trying to load the next image indefinitely.
            data["hoverSequenceWraparoundPoint"] = 1.0f;
        }

        m_model->setData(index, data);

        m_hoverSequenceNumSuccessiveFailures = 0;
    } else {
        // Retry

        m_hoverSequenceNumSuccessiveFailures++;
    }

    // Next image in the sequence (or same one if the retry limit wasn't reached yet) will be
    // loaded automatically, because slotHoverSequencePreviewJobFinished() will be triggered
    // even when PreviewJob fails.
}

void KFileItemModelRolesUpdater::slotHoverSequencePreviewJobFinished()
{
    const int index = m_model->index(m_hoverSequenceItem);
    if (index < 0) {
        m_hoverSequencePreviewJob = nullptr;
        return;
    }

    // Since a PreviewJob can only have one associated sequence index, we can only generate
    // one sequence image per job, so we have to start another one for the next index.

    // Load the next image in the sequence
    m_hoverSequencePreviewJob = nullptr;
    loadNextHoverSequencePreview();
}

void KFileItemModelRolesUpdater::resolveNextSortRole()
{
    if (m_state != ResolvingSortRole) {
        return;
    }

    QSet<KFileItem>::iterator it = m_pendingSortRoleItems.begin();
    while (it != m_pendingSortRoleItems.end()) {
        const KFileItem item = *it;
        const int index = m_model->index(item);

        // Continue if the sort role has already been determined for the
        // item, and the item has not been changed recently.
        if (!m_changedItems.contains(item) && m_model->data(index).contains(m_model->sortRole())) {
            it = m_pendingSortRoleItems.erase(it);
            continue;
        }

        applySortRole(index);
        m_pendingSortRoleItems.erase(it);
        break;
    }

    if (!m_pendingSortRoleItems.isEmpty()) {
        applySortProgressToModel();
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextSortRole);
    } else {
        m_state = Idle;

        // Prevent that we try to update the items twice.
        disconnect(m_model, &KFileItemModel::itemsMoved, this, &KFileItemModelRolesUpdater::slotItemsMoved);
        applySortProgressToModel();
        connect(m_model, &KFileItemModel::itemsMoved, this, &KFileItemModelRolesUpdater::slotItemsMoved);
        startUpdating();
    }
}

void KFileItemModelRolesUpdater::resolveNextPendingRoles()
{
    if (m_state != ResolvingAllRoles) {
        return;
    }

    while (!m_pendingIndexes.isEmpty()) {
        const int index = m_pendingIndexes.takeFirst();
        const KFileItem item = m_model->fileItem(index);

        if (m_finishedItems.contains(item)) {
            continue;
        }

        applyResolvedRoles(index, ResolveAll);
        m_finishedItems.insert(item);
        m_changedItems.remove(item);
        break;
    }

    if (!m_pendingIndexes.isEmpty()) {
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextPendingRoles);
    } else {
        m_state = Idle;

        if (m_clearPreviews) {
            // Only go through the list if there are items which might still have previews.
            if (m_finishedItems.count() != m_model->count()) {
                QHash<QByteArray, QVariant> data;
                data.insert("iconPixmap", QPixmap());
                data.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>()));

                for (int index = 0; index <= m_model->count(); ++index) {
                    if (m_model->data(index).contains("iconPixmap") || m_model->data(index).contains("hoverSequencePixmaps")) {
                        setModelData(index, data);
                    }
                }
            }
            m_clearPreviews = false;
        }

        if (!m_changedItems.isEmpty()) {
            updateChangedItems();
        }
    }
}

void KFileItemModelRolesUpdater::resolveRecentlyChangedItems()
{
    m_changedItems += m_recentlyChangedItems;
    m_recentlyChangedItems.clear();
    updateChangedItems();
}

void KFileItemModelRolesUpdater::applyChangedBalooRoles(const QString &file)
{
#if HAVE_BALOO
    const KFileItem item = m_model->fileItem(QUrl::fromLocalFile(file));

    if (item.isNull()) {
        // itemUrl is not in the model anymore, probably because
        // the corresponding file has been deleted in the meantime.
        return;
    }
    applyChangedBalooRolesForItem(item);
#else
    Q_UNUSED(file)
#endif
}

void KFileItemModelRolesUpdater::applyChangedBalooRolesForItem(const KFileItem &item)
{
#if HAVE_BALOO
    Baloo::File file(item.localPath());
    file.load();

    const KBalooRolesProvider &rolesProvider = KBalooRolesProvider::instance();
    QHash<QByteArray, QVariant> data;

    const auto roles = rolesProvider.roles();
    for (const QByteArray &role : roles) {
        // Overwrite all the role values with an empty QVariant, because the roles
        // provider doesn't overwrite it when the property value list is empty.
        // See bug 322348
        data.insert(role, QVariant());
    }

    QHashIterator<QByteArray, QVariant> it(rolesProvider.roleValues(file, m_roles));
    while (it.hasNext()) {
        it.next();
        data.insert(it.key(), it.value());
    }

    const int index = m_model->index(item);
    setModelData(index, data);
#else
#ifndef Q_CC_MSVC
    Q_UNUSED(item)
#endif
#endif
}

// dolphin-ng: an entry of the list of what happened lately (ng-recent's mark in UDS_EXTRA + 7). Whether such a line
// opens is the model's to say (the ones that stand for many files do, a folder listed as an event does not): what
// the folder holds does not change it
static bool ngRecentEntry(const KFileItem &item)
{
    return !item.isNull() && item.entry().stringValue(KIO::UDSEntry::UDS_EXTRA + 7) == QLatin1String("ngrecent");
}

void KFileItemModelRolesUpdater::slotDirectoryContentsCountReceived(const QString &path, int count, long long size)
{
    const bool getIsExpandableRole = m_roles.contains("isExpandable");
    const bool getSizeRole = m_roles.contains("size");

    if (getSizeRole || getIsExpandableRole) {
        const int index = m_model->index(QUrl::fromLocalFile(path));
        if (index >= 0) {
            QHash<QByteArray, QVariant> data;

            if (getSizeRole) {
                data.insert("count", count);
                data.insert("size", QVariant::fromValue(size));
            }
            if (getIsExpandableRole && !ngRecentEntry(m_model->fileItem(index))) {
                data.insert("isExpandable", count > 0);
            }

            setModelData(index, data);
        }
    }
}

void KFileItemModelRolesUpdater::startUpdating()
{
    if (m_state == Paused) {
        return;
    }

    if (m_finishedItems.count() == m_model->count()) {
        // All roles have been resolved already.
        m_state = Idle;
        return;
    }

    // Terminate all updates that are currently active.
    killPreviewJob();
    m_pendingIndexes.clear();

    QElapsedTimer timer;
    timer.start();

    // Determine the icons for the visible items synchronously.
    updateVisibleIcons();

    // A detailed update of the items in and near the visible area
    // only makes sense if sorting is finished.
    if (m_state == ResolvingSortRole) {
        return;
    }

    // Start the preview job or the asynchronous resolving of all roles.
    QList<int> indexes = indexesToResolve();

    if (m_previewShown) {
        m_pendingPreviewItems.clear();
        m_pendingPreviewItems.reserve(indexes.count());

        for (int index : std::as_const(indexes)) {
            const KFileItem item = m_model->fileItem(index);
            if (!m_finishedItems.contains(item)) {
                m_pendingPreviewItems.append(item);
            }
        }

        startPreviewJob();
    } else {
        m_pendingIndexes = indexes;
        // Trigger the asynchronous resolving of all roles.
        m_state = ResolvingAllRoles;
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextPendingRoles);
    }
}

void KFileItemModelRolesUpdater::updateVisibleIcons()
{
    int lastVisibleIndex = m_lastVisibleIndex;
    if (lastVisibleIndex <= 0) {
        // Guess a reasonable value for the last visible index if the view
        // has not told us about the real value yet.
        lastVisibleIndex = qMin(m_firstVisibleIndex + m_maximumVisibleItems, m_model->count() - 1);
        if (lastVisibleIndex <= 0) {
            lastVisibleIndex = qMin(200, m_model->count() - 1);
        }
    }

    QElapsedTimer timer;
    timer.start();

    // Try to determine the final icons for all visible items.
    int index;
    for (index = m_firstVisibleIndex; index <= lastVisibleIndex && timer.elapsed() < MaxBlockTimeout; ++index) {
        applyResolvedRoles(index, ResolveFast);
    }

    // KFileItemListView::initializeItemListWidget(KItemListWidget*) will load
    // preliminary icons (i.e., without mime type determination) for the
    // remaining items.
}

void KFileItemModelRolesUpdater::startPreviewJob()
{
    m_state = PreviewJobRunning;

    if (m_pendingPreviewItems.isEmpty()) {
        QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::slotPreviewJobFinished);
        return;
    }

    const KFileItemList items = m_pendingPreviewItems;
    m_pendingPreviewItems.clear();

    KIO::PreviewJob *job = new KIO::PreviewJob(items, cacheSize(), &m_enabledPlugins);
    job->setDevicePixelRatio(m_devicePixelRatio);
    if (job->uiDelegate()) {
        KJobWidgets::setWindow(job, qApp->activeWindow());
    }

    connect(job, &KIO::PreviewJob::gotPreview, this, &KFileItemModelRolesUpdater::slotGotPreview);
    connect(job, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotPreviewFailed);
    connect(job, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotPreviewJobFinished);

    m_previewJob = job;
}

QPixmap KFileItemModelRolesUpdater::transformPreviewPixmap(const QPixmap &pixmap)
{
    QPixmap scaledPixmap = pixmap;

    if (pixmap.isNull()) {
        return scaledPixmap;
    }

    if (!pixmap.hasAlpha() && m_iconSize.width() > KIconLoader::SizeSmallMedium && m_iconSize.height() > KIconLoader::SizeSmallMedium) {
        if (m_enlargeSmallPreviews) {
            KPixmapModifier::applyFrame(scaledPixmap, m_iconSize);
        } else {
            // Assure that small previews don't get enlarged. Instead they
            // should be shown centered within the frame.
            const QSize contentSize = KPixmapModifier::sizeInsideFrame(m_iconSize);
            const bool enlargingRequired = scaledPixmap.width() < contentSize.width() && scaledPixmap.height() < contentSize.height();
            if (enlargingRequired) {
                QSize frameSize = scaledPixmap.size() / scaledPixmap.devicePixelRatio();
                frameSize.scale(m_iconSize, Qt::KeepAspectRatio);

                QPixmap largeFrame(frameSize);
                largeFrame.fill(Qt::transparent);

                KPixmapModifier::applyFrame(largeFrame, frameSize);

                QPainter painter(&largeFrame);
                painter.drawPixmap((largeFrame.width() - scaledPixmap.width() / scaledPixmap.devicePixelRatio()) / 2,
                                   (largeFrame.height() - scaledPixmap.height() / scaledPixmap.devicePixelRatio()) / 2,
                                   scaledPixmap);
                scaledPixmap = largeFrame;
            } else {
                // The image must be shrunk as it is too large to fit into
                // the available icon size
                KPixmapModifier::applyFrame(scaledPixmap, m_iconSize);
            }
        }
    } else {
        KPixmapModifier::scale(scaledPixmap, m_iconSize * m_devicePixelRatio);
        scaledPixmap.setDevicePixelRatio(m_devicePixelRatio);
    }

    return scaledPixmap;
}

QSize KFileItemModelRolesUpdater::cacheSize()
{
    // PreviewJob internally caches items always with the size of
    // 128 x 128 pixels or 256 x 256 pixels. A (slow) downscaling is done
    // by PreviewJob if a smaller size is requested. For images KFileItemModelRolesUpdater must
    // do a downscaling anyhow because of the frame, so in this case only the provided
    // cache sizes are requested.
    // dolphin-ng: the cards show previews much larger than 256 px (the band of a Tessera is as wide as the card),
    // and a 256 px thumbnail stretched over them is blurred: the larger sizes of the thumbnail cache are used then
    const int side = qMax(m_iconSize.width(), m_iconSize.height());
    return side > 512 ? QSize(1024, 1024) : side > 256 ? QSize(512, 512) : side > 128 ? QSize(256, 256) : QSize(128, 128);
}

void KFileItemModelRolesUpdater::loadNextHoverSequencePreview()
{
    if (m_hoverSequenceItem.isNull() || m_hoverSequencePreviewJob) {
        return;
    }

    const int index = m_model->index(m_hoverSequenceItem);
    if (index < 0) {
        return;
    }

    // We generate the next few sequence indices in advance (buffering)
    const int maxSeqIdx = m_hoverSequenceIndex + 5;

    QHash<QByteArray, QVariant> data = m_model->data(index);

    if (!data.contains("hoverSequencePixmaps")) {
        // The pixmap at index 0 isn't used ("iconPixmap" will be used instead)
        data.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>() << QPixmap()));
        setModelData(index, data);
    }

    const QVector<QPixmap> pixmaps = data["hoverSequencePixmaps"].value<QVector<QPixmap>>();

    const int loadSeqIdx = pixmaps.size();

    float wap = -1.0f;
    if (data.contains("hoverSequenceWraparoundPoint")) {
        wap = data["hoverSequenceWraparoundPoint"].toFloat();
    }
    if (wap >= 1.0f && loadSeqIdx >= static_cast<int>(wap)) {
        // Reached the wraparound point -> no more previews to load.
        return;
    }

    if (loadSeqIdx > maxSeqIdx) {
        // Wait until setHoverSequenceState() is called with a higher sequence index.
        return;
    }

    KIO::PreviewJob *job = new KIO::PreviewJob({m_hoverSequenceItem}, cacheSize(), &m_enabledPlugins);

    job->setSequenceIndex(loadSeqIdx);
    if (job->uiDelegate()) {
        KJobWidgets::setWindow(job, qApp->activeWindow());
    }

    connect(job, &KIO::PreviewJob::gotPreview, this, &KFileItemModelRolesUpdater::slotHoverSequenceGotPreview);
    connect(job, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewFailed);
    connect(job, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewJobFinished);

    m_hoverSequencePreviewJob = job;
}

void KFileItemModelRolesUpdater::killHoverSequencePreviewJob()
{
    if (m_hoverSequencePreviewJob) {
        disconnect(m_hoverSequencePreviewJob, &KIO::PreviewJob::gotPreview, this, &KFileItemModelRolesUpdater::slotHoverSequenceGotPreview);
        disconnect(m_hoverSequencePreviewJob, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewFailed);
        disconnect(m_hoverSequencePreviewJob, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotHoverSequencePreviewJobFinished);
        m_hoverSequencePreviewJob->kill();
        m_hoverSequencePreviewJob = nullptr;
    }
}

void KFileItemModelRolesUpdater::updateChangedItems()
{
    if (m_state == Paused) {
        return;
    }

    if (m_changedItems.isEmpty()) {
        return;
    }

    m_finishedItems -= m_changedItems;

    if (m_resolvableRoles.contains(m_model->sortRole())) {
        m_pendingSortRoleItems += m_changedItems;

        if (m_state != ResolvingSortRole) {
            // Stop the preview job if necessary, and trigger the
            // asynchronous determination of the sort role.
            killPreviewJob();
            m_state = ResolvingSortRole;
            QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextSortRole);
        }

        return;
    }

    QList<int> visibleChangedIndexes;
    QList<int> invisibleChangedIndexes;
    visibleChangedIndexes.reserve(m_changedItems.size());
    invisibleChangedIndexes.reserve(m_changedItems.size());

    auto changedItemsIt = m_changedItems.begin();
    while (changedItemsIt != m_changedItems.end()) {
        const auto &item = *changedItemsIt;
        const int index = m_model->index(item);

        if (index < 0) {
            changedItemsIt = m_changedItems.erase(changedItemsIt);
            continue;
        }
        ++changedItemsIt;

        if (index >= m_firstVisibleIndex && index <= m_lastVisibleIndex) {
            visibleChangedIndexes.append(index);
        } else {
            invisibleChangedIndexes.append(index);
        }
    }

    std::sort(visibleChangedIndexes.begin(), visibleChangedIndexes.end());

    if (m_previewShown) {
        for (int index : std::as_const(visibleChangedIndexes)) {
            m_pendingPreviewItems.append(m_model->fileItem(index));
        }

        for (int index : std::as_const(invisibleChangedIndexes)) {
            m_pendingPreviewItems.append(m_model->fileItem(index));
        }

        if (!m_previewJob) {
            startPreviewJob();
        }
    } else {
        const bool resolvingInProgress = !m_pendingIndexes.isEmpty();
        m_pendingIndexes = visibleChangedIndexes + m_pendingIndexes + invisibleChangedIndexes;
        if (!resolvingInProgress) {
            // Trigger the asynchronous resolving of the changed roles.
            m_state = ResolvingAllRoles;
            QTimer::singleShot(0, this, &KFileItemModelRolesUpdater::resolveNextPendingRoles);
        }
    }
}

void KFileItemModelRolesUpdater::setModelData(int index, const QHash<QByteArray, QVariant> &data)
{
    const QScopedValueRollback<bool> guard(m_applyingChangesToModel, true);
    m_model->setData(index, data);
}

void KFileItemModelRolesUpdater::applySortRole(int index)
{
    QHash<QByteArray, QVariant> data;
    const KFileItem item = m_model->fileItem(index);

    if (m_model->sortRole() == "type") {
        if (!item.isMimeTypeKnown()) {
            item.determineMimeType();
        }
        const QString displayMime =
            !m_model->ngDisplayMime(index).isEmpty() ? m_model->ngDisplayMime(index) : (item.isMimeTypeKnown() ? item.mimetype() : QString());
        const bool contentWon = !displayMime.isEmpty() && displayMime != item.mimetype();
        data.insert("type", contentWon ? ngMimeComment(displayMime) : item.mimeComment());
    } else if (m_model->sortRole() == "size" && item.isLocalFile() && item.isDir()) {
        startDirectorySizeCounting(item, index);
        return;
    } else {
        // Probably the sort role is a baloo role - just determine all roles.
        data = rolesData(item, index);
    }

    setModelData(index, data);
}

void KFileItemModelRolesUpdater::applySortProgressToModel()
{
    // Inform the model about the progress of the resolved items,
    // so that it can give an indication when the sorting has been finished.
    const int resolvedCount = m_model->count() - m_pendingSortRoleItems.count();
    m_model->emitSortProgress(resolvedCount);
}

bool KFileItemModelRolesUpdater::applyResolvedRoles(int index, ResolveHint hint, const KFileItem &referenceItem)
{
    const KFileItem item = !referenceItem.isNull() && referenceItem.isMimeTypeKnown() ? referenceItem : m_model->fileItem(index);
    const bool resolveAll = (hint == ResolveAll);
    // dolphin-ng: the MIME type shown: the content type when it overruled the name, else the name's
    QString contentMime = index >= 0 ? m_model->ngDisplayMime(index) : QString();
    bool tookContentType = false;
    if (index >= 0 && item.isLocalFile() && !item.isDir() && !item.isSlow()) {
        const qint64 modified = ngModifiedMs(item);
        const QString told = NgContentType::instance()->known(item.localPath(), modified, item.size());
        if (told.isEmpty()) {
            NgContentType::instance()->request(item.localPath(), modified, item.size());
        } else if (ngContentTypeWins(item.mimetype(), told)) {
            const QScopedValueRollback<bool> guard(m_applyingChangesToModel, true);
            tookContentType = m_model->ngSetContentMimeType(index, told);
            if (tookContentType) {
                contentMime = told;
            }
        }
    }
    QString displayMime = contentMime;

    bool iconChanged = false;
    if (resolveAll && (!item.isMimeTypeKnown() || !item.isFinalIconKnown())) {
        item.determineMimeType();
        iconChanged = true;
    } else if (!m_model->data(index).contains("iconName")) {
        iconChanged = true;
    }
    if (displayMime.isEmpty() && item.isMimeTypeKnown()) {
        displayMime = item.mimetype();
    }
    const bool wantsType = m_roles.contains("type") || m_model->sortRole() == "type" || m_model->rawGroupRole() == "type";

    if (iconChanged || resolveAll || m_clearPreviews) {
        if (index < 0) {
            return false;
        }

        QHash<QByteArray, QVariant> data;
        if (resolveAll) {
            data = rolesData(item, index);
        }

        // dolphin-ng: the content type won for display only: make the icon and Type from it; otherwise keep the
        // KFileItem's own icon (which may be a folder's own) and type
        const bool contentWon = !contentMime.isEmpty() && contentMime != item.mimetype();
        const QString iconName = contentWon ? ngMimeIconName(displayMime) : item.iconName();
        if (!iconName.isEmpty()) {
            data.insert("iconName", iconName);
        }
        if (!displayMime.isEmpty()) {
            data.insert("ngMime", displayMime);
            if (contentWon) {
                // cached for the layout, even when the Type column is hidden (no QMimeDatabase while painting)
                data.insert("type", ngMimeComment(displayMime));
            } else if (wantsType) {
                data.insert("type", item.mimeComment());
            }
        }

        if (m_clearPreviews) {
            data.insert("iconPixmap", QPixmap());
            data.insert("hoverSequencePixmaps", QVariant::fromValue(QVector<QPixmap>()));
        }

        setModelData(index, data);
        return true;
    }

    if (tookContentType) {
        QHash<QByteArray, QVariant> data;
        data.insert("ngMime", displayMime);
        const bool contentWon = !displayMime.isEmpty() && displayMime != item.mimetype();
        if (contentWon) {
            const QString iconName = ngMimeIconName(displayMime);
            if (!iconName.isEmpty()) {
                data.insert("iconName", iconName);
            }
            data.insert("type", ngMimeComment(displayMime));
        } else if (wantsType) {
            data.insert("type", item.mimeComment());
        }
        if (m_roles.contains("ngContent")) {
            ngContentData(item, displayMime, &data);
        }
        setModelData(index, data);
    }

    return false;
}

void KFileItemModelRolesUpdater::ngContentTypeRetry(const QString &path)
{
    const int index = m_model->index(QUrl::fromLocalFile(path));
    if (index < 0) {
        return; // filtered out or gone; another model showing the path gets its own retry signal
    }
    const KFileItem item = m_model->fileItem(index);
    if (!item.isLocalFile() || item.isDir() || item.isSlow()) {
        return;
    }
    // the item was marked finished after its earlier resolution: let the normal changed-items path resolve it again,
    // so applyResolvedRoles() asks NgContentType once more (after its negative-cache/backoff delay)
    m_finishedItems.remove(item);
    m_changedItems.insert(item);
    updateChangedItems();
}

void KFileItemModelRolesUpdater::ngContentTypeFound(const QString &path)
{
    const int index = m_model->index(QUrl::fromLocalFile(path));
    if (index < 0) {
        return;
    }
    const KFileItem item = m_model->fileItem(index);
    if (!item.isLocalFile() || item.isDir() || item.isSlow()) {
        return;
    }
    const QString told = NgContentType::instance()->known(item.localPath(), ngModifiedMs(item), item.size());
    if (!ngContentTypeWins(item.mimetype(), told)) {
        return;
    }
    // the item takes the type for display, and the roles that were made from the old one are made again: the view
    // draws the badge, the icon and the Type column from them (a changed role lays the row or card out again)
    {
        const QScopedValueRollback<bool> guard(m_applyingChangesToModel, true);
        if (!m_model->ngSetContentMimeType(index, told)) {
            return;
        }
    }
    QHash<QByteArray, QVariant> data;
    const QString iconName = ngMimeIconName(told);
    if (!iconName.isEmpty()) {
        data.insert("iconName", iconName);
    }
    data.insert("ngMime", told);
    // cached for the layout, even when the Type column is hidden (no QMimeDatabase while painting)
    data.insert("type", ngMimeComment(told));
    // what is inside it (pages, duration...) is read by its type: what was read as text is read again now
    if (m_roles.contains("ngContent")) {
        ngContentData(item, told, &data);
    }
    setModelData(index, data);
}

void KFileItemModelRolesUpdater::startDirectorySizeCounting(const KFileItem &item, int index)
{
    if (ContentDisplaySettings::directorySizeMode() == ContentDisplaySettings::EnumDirectorySizeMode::None) {
        return;
    }

    // Set any remote files to unknown size (-1).
    if (!item.isLocalFile()) {
        resetSizeData(index, -1);
        return;
    }
    const bool countsOnly = ContentDisplaySettings::directorySizeMode() == ContentDisplaySettings::EnumDirectorySizeMode::ContentCount || item.isSlow();
    // dolphin-ng: a folder whose size was counted before keeps it until the new count is there. Set back to zero
    // first, a folder in a view sorted by size went to the place of the empty ones and came back a moment later, every
    // time it was counted again: when the pointer came over it (its hover previews change the item, and a changed item
    // has its roles resolved again), and when something changed inside it (2026-12-10)
    if (countsOnly || !m_model->data(index).contains("count")) {
        resetSizeData(index);
    }

    if (countsOnly) {
        // fastpath no recursion necessary
        auto data = m_model->data(index);
        if (data.value("size") == -2) {
            // means job already started
            return;
        }

        auto url = item.url();
        if (!item.localPath().isEmpty()) {
            // optimization for desktop:/, trash:/
            url = QUrl::fromLocalFile(item.localPath());
        }

        data.insert("size", -2); // invalid size, -1 means size unknown

        setModelData(index, data);

        // Use KIO flags to exclude dot entries at the source to simplify counting
        KIO::ListJob::ListFlags flags = KIO::ListJob::ListFlag::ExcludeDotAndDotDot;
        if (!m_model->showHiddenFiles()) {
            flags |= KIO::ListJob::ListFlag::ExcludeHidden;
        }

        auto listJob = KIO::listDir(url, KIO::HideProgressInfo, flags);

        // Define a local counter to accumulate results for THIS specific job instance.
        // Using a shared pointer allows the lambda batches to share and update the same state.
        auto totalCount = std::make_shared<int>(0);

        QObject::connect(listJob, &KIO::ListJob::entries, this, [this, item, totalCount](const KJob *job, const KIO::UDSEntryList &list) {
            Q_UNUSED(job)
            int index = m_model->index(item);
            if (index < 0) {
                return;
            }

            // Accumulate entries for this batch into our job-specific counter
            if (!m_model->showDirectoriesOnly()) {
                *totalCount += list.size();
            } else {
                for (const KIO::UDSEntry &entry : list) {
                    if (entry.isDir()) {
                        (*totalCount)++;
                    }
                }
            }

            const int entryCount = *totalCount;
            auto data = m_model->data(index);
            int origCount = data.value("count").toInt();

            QHash<QByteArray, QVariant> newData;
            QVariant expandable = data.value("isExpandable");
            if (!ngRecentEntry(m_model->fileItem(index)) && (expandable.isNull() || expandable.toBool() != (entryCount > 0))) {
                // if expandable has changed
                newData.insert("isExpandable", entryCount > 0);
            }

            if (origCount != entryCount) {
                newData.insert("count", entryCount);
            }

            if (!newData.isEmpty()) {
                setModelData(index, newData);
            }
        });
        return;
    }

    // Tell m_directoryContentsCounter that we want to count the items
    // inside the directory. The result will be received in slotDirectoryContentsCountReceived.
    const QString path = item.localPath();
    const auto priority = index >= m_firstVisibleIndex && index <= m_lastVisibleIndex ? KDirectoryContentsCounter::PathCountPriority::High
                                                                                      : KDirectoryContentsCounter::PathCountPriority::Normal;

    m_directoryContentsCounter->scanDirectory(path, priority);
}

QHash<QByteArray, QVariant> KFileItemModelRolesUpdater::rolesData(const KFileItem &item, int index)
{
    QHash<QByteArray, QVariant> data;

    const bool getSizeRole = m_roles.contains("size");
    const bool getIsExpandableRole = m_roles.contains("isExpandable");

    if ((getSizeRole || getIsExpandableRole) && item.isDir()) {
        startDirectorySizeCounting(item, index);
    }

    if (m_roles.contains("extension")) {
        // TODO KF6 use KFileItem::suffix 464722
        data.insert("extension", QFileInfo(item.name()).suffix());
    }

    const QString displayMime =
        !m_model->ngDisplayMime(index).isEmpty() ? m_model->ngDisplayMime(index) : (item.isMimeTypeKnown() ? item.mimetype() : QString());
    const bool contentWon = !displayMime.isEmpty() && displayMime != item.mimetype();
    if (m_roles.contains("type") || contentWon) {
        // the display MIME's description is resolved here (not while painting), and kept even without a Type column
        data.insert("type", contentWon ? ngMimeComment(displayMime) : item.mimeComment());
    }

    if (m_roles.contains("ngContent")) {
        ngContentData(item, displayMime, &data);
    }

    QStringList overlays = item.overlays();
    for (KOverlayIconPlugin *it : std::as_const(m_overlayIconsPlugin)) {
        overlays.append(it->getOverlays(item.url()));
    }
    if (!overlays.isEmpty()) {
        data.insert("iconOverlays", overlays);
    }

#if HAVE_BALOO
    if (m_balooFileMonitor) {
        m_balooFileMonitor->addFile(item.localPath());
        applyChangedBalooRolesForItem(item);
    }
#endif
    return data;
}

void KFileItemModelRolesUpdater::ngContentData(const KFileItem &item, const QString &displayMime, QHash<QByteArray, QVariant> *data)
{
    if (item.isNull() || !item.isLocalFile()) {
        return;
    }
    const QString mime = !displayMime.isEmpty() ? displayMime : (item.isMimeTypeKnown() ? item.mimetype() : QString());
    if (mime.isEmpty()) {
        item.determineMimeType();
    }
    const NgFileFacts *facts = NgFacts::instance()->facts(item.localPath(), mime.isEmpty() ? item.mimetype() : mime, item.isDir(),
                                                          ngModifiedMs(item), item.isDir() ? 0 : qint64(item.size()));
    if (!facts) {
        return; // being read: NgFacts::ready brings it here again
    }
    QString key, group;
    const QString text = ngContentText(*facts, &key, &group);
    data->insert("ngContent", text);
    data->insert("ngContentSort", key);
    data->insert("ngContentGroup", group);
}

void KFileItemModelRolesUpdater::slotOverlaysChanged(const QUrl &url, const QStringList &)
{
    const KFileItem item = m_model->fileItem(url);
    if (item.isNull()) {
        return;
    }
    const int index = m_model->index(item);
    QHash<QByteArray, QVariant> data = m_model->data(index);
    QStringList overlays = item.overlays();
    for (KOverlayIconPlugin *it : std::as_const(m_overlayIconsPlugin)) {
        overlays.append(it->getOverlays(url));
    }
    data.insert("iconOverlays", overlays);
    m_model->setData(index, data);
}

void KFileItemModelRolesUpdater::updateAllPreviews()
{
    if (m_state == Paused) {
        m_previewChangedDuringPausing = true;
    } else {
        m_finishedItems.clear();
        startUpdating();
    }
}

void KFileItemModelRolesUpdater::killPreviewJob()
{
    if (m_previewJob) {
        disconnect(m_previewJob, &KIO::PreviewJob::gotPreview, this, &KFileItemModelRolesUpdater::slotGotPreview);
        disconnect(m_previewJob, &KIO::PreviewJob::failed, this, &KFileItemModelRolesUpdater::slotPreviewFailed);
        disconnect(m_previewJob, &KIO::PreviewJob::finished, this, &KFileItemModelRolesUpdater::slotPreviewJobFinished);
        m_previewJob->kill();
        m_previewJob = nullptr;
        m_pendingPreviewItems.clear();
    }
}

QList<int> KFileItemModelRolesUpdater::indexesToResolve() const
{
    const int count = m_model->count();

    QList<int> result;
    result.reserve(qMin(count, (m_lastVisibleIndex - m_firstVisibleIndex + 1) + ResolveAllItemsLimit + (2 * m_maximumVisibleItems)));

    // Add visible items.
    // Resolve files first, their previews are quicker.
    QList<int> visibleDirs;
    for (int i = m_firstVisibleIndex; i <= m_lastVisibleIndex; ++i) {
        const KFileItem item = m_model->fileItem(i);
        if (item.isDir()) {
            visibleDirs.append(i);
        } else {
            result.append(i);
        }
    }

    result.append(visibleDirs);

    // We need a reasonable upper limit for number of items to resolve after
    // and before the visible range. m_maximumVisibleItems can be quite large
    // when using Compact View.
    const int readAheadItems = qMin(ReadAheadPages * m_maximumVisibleItems, ResolveAllItemsLimit / 2);

    // Add items after the visible range.
    const int endExtendedVisibleRange = qMin(m_lastVisibleIndex + readAheadItems, count - 1);
    for (int i = m_lastVisibleIndex + 1; i <= endExtendedVisibleRange; ++i) {
        result.append(i);
    }

    // Add items before the visible range in reverse order.
    const int beginExtendedVisibleRange = qMax(0, m_firstVisibleIndex - readAheadItems);
    for (int i = m_firstVisibleIndex - 1; i >= beginExtendedVisibleRange; --i) {
        result.append(i);
    }

    // Add items on the last page.
    const int beginLastPage = qMax(endExtendedVisibleRange + 1, count - m_maximumVisibleItems);
    for (int i = beginLastPage; i < count; ++i) {
        result.append(i);
    }

    // Add items on the first page.
    const int endFirstPage = qMin(beginExtendedVisibleRange, m_maximumVisibleItems);
    for (int i = 0; i < endFirstPage; ++i) {
        result.append(i);
    }

    // Continue adding items until ResolveAllItemsLimit is reached.
    int remainingItems = ResolveAllItemsLimit - result.count();

    for (int i = endExtendedVisibleRange + 1; i < beginLastPage && remainingItems > 0; ++i) {
        result.append(i);
        --remainingItems;
    }

    for (int i = beginExtendedVisibleRange - 1; i >= endFirstPage && remainingItems > 0; --i) {
        result.append(i);
        --remainingItems;
    }

    return result;
}

void KFileItemModelRolesUpdater::trimHoverSequenceLoadedItems()
{
    static const size_t maxLoadedItems = 20;

    size_t loadedItems = m_hoverSequenceLoadedItems.size();
    while (loadedItems > maxLoadedItems) {
        const KFileItem item = m_hoverSequenceLoadedItems.front();

        m_hoverSequenceLoadedItems.pop_front();
        loadedItems--;

        const int index = m_model->index(item);
        if (index >= 0) {
            QHash<QByteArray, QVariant> data = m_model->data(index);
            data["hoverSequencePixmaps"] = QVariant::fromValue(QVector<QPixmap>() << QPixmap());
            m_model->setData(index, data);
        }
    }
}

void KFileItemModelRolesUpdater::resetSizeData(const int index, const int size)
{
    auto data = m_model->data(index);
    data.insert("size", size);
    setModelData(index, data);
}

void KFileItemModelRolesUpdater::recountDirectoryItems(const QList<QUrl> &directories)
{
    for (const auto &dir : directories) {
        auto index = m_model->index(dir);
        if (index < 0) {
            continue;
        }
        auto item = m_model->fileItem(index);
        if (item.isDir()) {
            startDirectorySizeCounting(item, index);
        }
    }
}

// dolphin-ng: live sizes. Dolphin counts a folder again when something is added to or removed from the folder on
// show; what happens deeper (a download into a subfolder, a build) left the size and the "newest inside" date of
// the folder as they were until the view was reloaded. The ng-fsevents service knows which folders of the home
// changed since a given second: every five seconds it is asked, and the folders on show that hold one of them are
// counted again. Nothing happens without the service (one failed call and the asking stops), while the view is
// paused, when neither the size nor the newest date is shown, or outside local folders. A folder that changes all
// the time (a build) is counted at most every 15 seconds.
void KFileItemModelRolesUpdater::ngAskWhatChanged()
{
    if (m_ngAsking || m_state == Paused || !(m_roles.contains("size") || m_roles.contains("ngNewest")) || !m_model->directory().isLocalFile()) {
        return;
    }
    m_ngAsking = true;
    const qint64 askedAt = QDateTime::currentSecsSinceEpoch();
    QDBusMessage call = QDBusMessage::createMethodCall(QStringLiteral("org.ng.FsEvents1"), QStringLiteral("/org/ng/FsEvents1"), QStringLiteral("org.ng.FsEvents1"),
                                                       QStringLiteral("ChangedSince"));
    call << qlonglong(m_ngAskedAt);
    auto watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(call, 2000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, askedAt](QDBusPendingCallWatcher *watcher) {
        watcher->deleteLater();
        m_ngAsking = false;
        const QDBusPendingReply<QStringList> reply = *watcher;
        if (reply.isError()) {
            m_ngChangesTimer->stop(); // (no service here: nothing to ask)
            return;
        }
        m_ngAskedAt = askedAt;
        const QUrl shown = m_model->directory();
        if (!shown.isLocalFile()) {
            return;
        }
        // (the service speaks of real paths: a home reached through a link is compared by its real path)
        QString root = QFileInfo(shown.toLocalFile()).canonicalFilePath();
        if (root.isEmpty()) {
            return;
        }
        if (!root.endsWith(QLatin1Char('/'))) {
            root += QLatin1Char('/');
        }
        QSet<QString> names;
        const QStringList changed = reply.value();
        for (const QString &folder : changed) {
            if (folder.startsWith(root)) {
                names.insert(folder.mid(root.size()).section(QLatin1Char('/'), 0, 0));
            }
        }
        names.unite(m_ngWaiting);
        m_ngWaiting.clear();
        QList<QUrl> again;
        for (const QString &name : std::as_const(names)) {
            if (name.isEmpty()) {
                continue;
            }
            qint64 &countedAt = m_ngCountedAt[name];
            if (askedAt - countedAt < 15) {
                m_ngWaiting.insert(name); // (too soon: at a later turn)
                continue;
            }
            countedAt = askedAt;
            QUrl url = shown;
            url.setPath(shown.path() + (shown.path().endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + name);
            again.append(url);
        }
        if (m_ngCountedAt.size() > 2000) {
            m_ngCountedAt.clear();
        }
        if (!again.isEmpty()) {
            qCDebug(DolphinDebug) << "ng: changed below, counted again:" << again;
            recountDirectoryItems(again);
        }
    });
}

#include "moc_kfileitemmodelrolesupdater.cpp"
