/*
 * SPDX-FileCopyrightText: 2011 Peter Penz <peter.penz19@gmail.com>
 *
 * Based on the Itemviews NG project from Trolltech Labs
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemlistwidget.h"

#include "private/ngfacts.h"
#include "ngcatalogue.h" // dolphin-ng: the languages of its own texts, see ngTr
#include "kfileitemlistview.h"
#include "kstandarditemlistview.h" // dolphin-ng: the layout, for the selection toggle
#include <QUrl>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGraphicsObject>

#include "kitemlistview.h"
#include "private/kitemlistselectiontoggle.h"

#include <KConfigGroup>
#include <KIO/UDSEntry>
#include <KLocalizedString>
#include <kio_version.h>
#include <KSharedConfig>

#include <QDateTime>
#include <QPixmapCache>
#include <QHash>
#include <QPointer>
#include <QThread>
#include <QTemporaryDir>
#include <QUuid>
#include <QtConcurrentRun>
#include <atomic>
#include <memory>

#include <QApplication>
#include <QSet>
#include <QLinearGradient>
#include <KApplicationTrader>
#include <KService>
#include <QDir>
#include <QFileSystemWatcher>
#include <QFileInfo>
#include <QProcess>
#include <QFile>
#include <QCoreApplication>
#include <QStandardPaths>
#include <signal.h>
#if defined(Q_OS_UNIX)
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <tuple>
#include <cmath>
#include <algorithm>
#include <QCache>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <QStyleOption>
#include <QGuiApplication>
#include <QKeyEvent>
#include <KFileMetaData/UserMetaData>
#include <KRecentDocument>
#include <QTimer>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <climits>

KItemListWidgetInformant::KItemListWidgetInformant() = default;

KItemListWidgetInformant::~KItemListWidgetInformant() = default;

KItemListWidget::KItemListWidget(KItemListWidgetInformant *informant, QGraphicsItem *parent)
    : QGraphicsWidget(parent)
    , m_informant(informant)
    , m_index(-1)
    , m_selected(false)
    , m_current(false)
    , m_hovered(false)
    , m_expansionAreaHovered(false)
    , m_alternateBackground(false)
    , m_enabledSelectionToggle(false)
    , m_clickHighlighted(false)
    , m_data()
    , m_visibleRoles()
    , m_columnWidths()
    , m_leftPadding(0)
    , m_rightPadding(0)
    , m_styleOption()
    , m_siblingsInfo()
    , m_hoverOpacity(0)
    , m_hoverCache(nullptr)
    , m_hoverSequenceIndex(0)
    , m_selectionToggle(nullptr)
    , m_editedRole()
    , m_iconSize(-1)
{
    connect(&m_hoverSequenceTimer, &QTimer::timeout, this, &KItemListWidget::slotHoverSequenceTimerTimeout);
    // dolphin-ng: an item is drawn once and kept as a picture; while the view scrolls the picture is only moved.
    // The drawn rows and cards (rounded sheets, the file's drawing, gradients, text) were painted again from nothing
    // at every frame, for every item in view: scrolling kept two processor cores busy, eight times stock Dolphin.
    // An item that changes (hover, selection, new data) is painted again as before. DOLPHIN_NG_ITEM_CACHE=off: as it was
    static const bool cached = ngSetting("ITEM_CACHE").toLower() != QLatin1String("off"); // (dolphinrc [DolphinNG], or the environment)
    if (cached) {
        // (the pictures live in Qt's pixmap cache, 10 MiB by default: a window of large cards needs more than that,
        // and a cache too small gives the pictures up and paints everything again)
        static const bool roomy = [] {
            if (QPixmapCache::cacheLimit() < 96 * 1024) {
                QPixmapCache::setCacheLimit(96 * 1024);
            }
            return true;
        }();
        Q_UNUSED(roomy)
        setCacheMode(QGraphicsItem::DeviceCoordinateCache);
    }
}

bool KItemListWidget::event(QEvent *event)
{
    // The kept picture of the item (the cache mode of the constructor) is made again when the item says so with
    // update(). What it is drawn with can also change without the item being told: the window becoming active or not
    // (the rows dim), the palette, the style, the font. A plain repaint of the view drew it anew then; now the item asks
    switch (event->type()) {
    case QEvent::WindowActivate:
    case QEvent::WindowDeactivate:
    case QEvent::PaletteChange:
    case QEvent::StyleChange:
    case QEvent::FontChange:
    case QEvent::LayoutDirectionChange:
        update();
        break;
    default:
        break;
    }
    return QGraphicsWidget::event(event);
}

KItemListWidget::~KItemListWidget()
{
    clearHoverCache();
}

void KItemListWidget::setIndex(int index)
{
    if (m_index != index) {
        delete m_selectionToggle;
        m_selectionToggle = nullptr;

        m_hoverOpacity = 0;

        clearHoverCache();

        m_index = index;
    }
}

int KItemListWidget::index() const
{
    return m_index;
}

void KItemListWidget::setData(const QHash<QByteArray, QVariant> &data, const QSet<QByteArray> &roles)
{
    clearHoverCache();
    if (roles.isEmpty()) {
        m_data = data;
        dataChanged(m_data);
    } else {
        for (const QByteArray &role : roles) {
            m_data[role] = data[role];
        }
        dataChanged(m_data, roles);
    }
    update();
}

QHash<QByteArray, QVariant> KItemListWidget::data() const
{
    return m_data;
}

QVariant KItemListWidget::value(const QByteArray &key) const
{
    return m_data.value(key);
}

namespace
{
struct NgCached {
    bool present = false;
    QString value;
};
QHash<QByteArray, NgCached> &ngCache()
{
    static QHash<QByteArray, NgCached> cache;
    return cache;
}
int ngGeneration = 0;
}

NgSettings *NgSettings::instance()
{
    static NgSettings settings;
    return &settings;
}

void ngSettingsInvalidate()
{
    ngCache().clear();
    ++ngGeneration;
    Q_EMIT NgSettings::instance()->changed();
}

int ngSettingsGeneration()
{
    return ngGeneration;
}

// The texts are written in the code in English and in Italian; the other languages are catalogues,
// po/<language>/dolphin-ng.po (see ng/translations/README.md), looked up by the English text (NgCatalogue). Not KDE's
// i18n: that one wants its "%1" filled in by the same call, and these texts are used as they are, or filled in by
// QString::arg().
static const NgCatalogue &ngCatalogue()
{
    static const NgCatalogue catalogue("dolphin-ng", DOLPHIN_NG_LOCALEDIR);
    return catalogue;
}

QString ngTr(const char *english, const char *italian)
{
    return ngCatalogue().text(english, italian);
}

QString ngTrc(const char *context, const char *english, const char *italian)
{
    return ngCatalogue().text(context, english, italian);
}

QString ngTrn(qint64 count, const char *one, const char *many, const char *oneItalian, const char *manyItalian)
{
    return ngCatalogue().text(count, one, many, oneItalian, manyItalian);
}

// The look Dolphin NG starts with, where it differs from "not set": the sidebar over the blurred desktop, cards
// in look B that fill the row, the type badge inside the card, a diagonal rim, the object mark.
static QString ngDefault(const QByteArray &name)
{
    static const QHash<QByteArray, QString> defaults = {
        {"GLASS_MODE", QStringLiteral("live")},
        {"GLASS_RIM", QStringLiteral("diagonal")},
        {"CARDS", QStringLiteral("b")},
        {"CARDS_FIT", QStringLiteral("stretch")},
        {"CARDS_BADGE", QStringLiteral("band")}, // (the glass band of the Scheda; the Tessera reads it as "inside")
        {"MARK", QStringLiteral("object")},
        {"TABS", QStringLiteral("titlebar")}, // the tabs in the title bar, with the sidebar button before them ("top": above the location bar, under the window manager's title bar; "classic": above the files, as in Dolphin)
    };
    return defaults.value(name);
}

// Values are cached: the row painting asks for them many times per frame. ngSettingsInvalidate() clears the cache.
QString ngSetting(const char *name, const QString &fallback)
{
    const QByteArray key(name);
    auto it = ngCache().constFind(key);
    if (it == ngCache().constEnd()) {
        NgCached entry;
        const QByteArray variable = QByteArray("DOLPHIN_NG_") + name;
        if (qEnvironmentVariableIsSet(variable.constData())) {
            entry.present = true;
            entry.value = qEnvironmentVariable(variable.constData());
        } else {
            const KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG"));
            entry.present = group.hasKey(name);
            entry.value = group.readEntry(name, QString());
            if (!entry.present && !ngDefault(key).isEmpty()) {
                entry.present = true;
                entry.value = ngDefault(key);
            }
        }
        it = ngCache().insert(key, entry);
    }
    return it->present ? it->value : fallback;
}

int ngSettingInt(const char *name, int fallback)
{
    bool ok = false;
    const int value = ngSetting(name).toInt(&ok);
    return ok ? value : fallback;
}

bool ngSectionCollapsed(const QString &key)
{
    return ngSetting("SIDEBAR_COLLAPSED").split(QLatin1Char(','), Qt::SkipEmptyParts).contains(key);
}

void ngToggleSection(const QString &key)
{
    QStringList keys = ngSetting("SIDEBAR_COLLAPSED").split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (keys.contains(key)) {
        keys.removeAll(key);
    } else {
        keys.append(key);
    }
    setNgSetting("SIDEBAR_COLLAPSED", keys.join(QLatin1Char(',')));
    ngSettingsInvalidate();
}

void ngDrawChevron(QPainter *painter, const QRectF &box, bool collapsed, const QColor &ink)
{
    const qreal r = qMin(box.width(), box.height()) * 0.28;
    const QPointF c = box.center();
    QPainterPath path;
    if (collapsed) { // pointing right
        path.moveTo(c.x() - r * 0.5, c.y() - r);
        path.lineTo(c.x() + r * 0.5, c.y());
        path.lineTo(c.x() - r * 0.5, c.y() + r);
    } else { // pointing down
        path.moveTo(c.x() - r, c.y() - r * 0.5);
        path.lineTo(c.x(), c.y() + r * 0.5);
        path.lineTo(c.x() + r, c.y() - r * 0.5);
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(path);
    painter->restore();
}

void setNgSetting(const char *name, const QString &value)
{
    KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG"));
    if (value.isEmpty() && ngDefault(QByteArray(name)).isEmpty()) {
        group.deleteEntry(name);
    } else {
        group.writeEntry(name, value);
    }
    group.sync();
    ngCache().remove(QByteArray(name));
}

bool ngSettingFromEnvironment(const char *name)
{
    const QByteArray variable = QByteArray("DOLPHIN_NG_") + name;
    return qEnvironmentVariableIsSet(variable.constData());
}

NgCardStyle ngCardStyle()
{
    const QString look = ngSetting("CARDS").toLower();
    if (look == QLatin1String("b") || look == QLatin1String("scheda")) {
        return NgCardStyle::Scheda;
    }
    if (look == QLatin1String("c") || look == QLatin1String("dossier")) {
        return NgCardStyle::Dossier;
    }
    return NgCardStyle::Tessera;
}

NgCardStyle ngCardStyle(const QGraphicsItem *item)
{
    for (const QGraphicsItem *it = item; it; it = it->parentItem()) {
        if (const QGraphicsObject *object = it->toGraphicsObject()) {
            const QVariant own = object->property("_ng_card_style");
            if (own.isValid() && own.toInt() >= 0) {
                return NgCardStyle(qBound(0, own.toInt(), 2));
            }
        }
    }
    return ngCardStyle();
}

static KConfigGroup ngFolderLooks()
{
    return KSharedConfig::openConfig(QStringLiteral("dolphin-ng-foldersrc"))->group(QStringLiteral("CardLook"));
}

static QString ngFolderKey(const QUrl &url)
{
    return url.adjusted(QUrl::StripTrailingSlash | QUrl::NormalizePathSegments).toString();
}

QString ngFolderCardLook(const QUrl &url)
{
    return url.isEmpty() ? QString() : ngFolderLooks().readEntry(ngFolderKey(url), QString());
}

void ngSetFolderCardLook(const QUrl &url, const QString &look)
{
    if (url.isEmpty()) {
        return;
    }
    KConfigGroup group = ngFolderLooks();
    if (look.isEmpty()) {
        group.deleteEntry(ngFolderKey(url));
    } else {
        group.writeEntry(ngFolderKey(url), look);
    }
    group.sync();
}

bool ngPanelsFlush()
{
    // (with the panels in relief too: the card in relief runs past the window's side and foot, 2026-12-20)
    return ngSetting("PANELS_EDGE").toLower() == QLatin1String("flush");
}

int ngPanelLook()
{
    if (!ngAurora()) {
        return 0;
    }
    const QString look = KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Common")).readEntry("PanelLook", QString());
    return look == QLatin1String("raised") ? 1 : look == QLatin1String("tinted") ? 2 : 0;
}

QColor ngAuroraSecondOf(const QColor &first)
{
    const qreal accentHue = QGuiApplication::palette().color(QPalette::Active, QPalette::Highlight).hslHueF();
    const qreal hue = accentHue < 0 ? 0.58 : accentHue;
    qreal second = std::fmod(hue + 0.17, 1.0);
    const QString set = KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Common")).readEntry("AuroraSecondAccent", QString());
    if (const QColor chosen(set); !set.isEmpty() && chosen.isValid() && chosen.hslHueF() >= 0) {
        const qreal apart = std::abs(chosen.hslHueF() - hue);
        if (std::min(apart, 1.0 - apart) > 0.05) {
            second = chosen.hslHueF();
        }
    }
    QColor c = QColor::fromHslF(second, first.hslSaturationF(), first.lightnessF());
    c.setAlphaF(first.alphaF());
    return c;
}

static KConfigGroup ngFolderColumnsGroup()
{
    return KSharedConfig::openConfig(QStringLiteral("dolphin-ng-foldersrc"))->group(QStringLiteral("Columns"));
}

QString ngFolderColumns(const QUrl &url)
{
    return url.isEmpty() ? QString() : ngFolderColumnsGroup().readEntry(ngFolderKey(url), QString());
}

void ngSetFolderColumns(const QUrl &url, const QString &columns)
{
    if (url.isEmpty()) {
        return;
    }
    KConfigGroup group = ngFolderColumnsGroup();
    if (columns.isEmpty()) {
        group.deleteEntry(ngFolderKey(url));
    } else {
        group.writeEntry(ngFolderKey(url), columns);
    }
    group.sync();
}

bool ngCardsStretch()
{
    return ngSetting("CARDS_FIT").toLower() == QLatin1String("stretch");
}

static QList<NgQuickAction> ngQuickActionsCompute(const QString &localPath, const QString &mime, const QString &appMime);

NgModifiers *NgModifiers::self()
{
    static NgModifiers *instance = new NgModifiers();
    return instance;
}

NgModifiers::NgModifiers()
{
    qApp->installEventFilter(this); // every key that goes down or up, whichever widget has the focus
}

bool NgModifiers::selecting()
{
    return QGuiApplication::queryKeyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
}

bool NgModifiers::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease || event->type() == QEvent::ApplicationDeactivate
        || event->type() == QEvent::WindowDeactivate) {
        bool now = m_selecting;
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
            const auto *key = static_cast<QKeyEvent *>(event);
            const Qt::KeyboardModifiers held = key->modifiers();
            now = held & (Qt::ControlModifier | Qt::ShiftModifier);
            // (the press of Ctrl itself already carries it; its release no longer does)
        } else {
            now = false;
        }
        if (now != m_selecting) {
            m_selecting = now;
            Q_EMIT changed();
        }
    }
    return QObject::eventFilter(watched, event);
}

NgPins *NgPins::self()
{
    static NgPins *instance = new NgPins();
    return instance;
}

NgPins::NgPins()
{
    m_paths = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG")).readEntry("PinnedPaths", QStringList());
    m_save.setSingleShot(true);
    m_save.setInterval(0);
    connect(&m_save, &QTimer::timeout, this, [this] {
        KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG"));
        group.writeEntry("PinnedPaths", m_paths);
        group.sync();
        Q_EMIT changed();
    });
}

QStringList NgPins::paths() const
{
    return m_paths;
}

bool NgPins::contains(const QString &path) const
{
    return m_paths.contains(path);
}

void NgPins::set(const QString &path, bool pinned)
{
    if (path.isEmpty() || pinned == m_paths.contains(path)) {
        return;
    }
    if (pinned) {
        m_paths.append(path);
    } else {
        m_paths.removeAll(path);
    }
    m_save.start();
}

void NgPins::unpin(const QString &path)
{
    KFileMetaData::UserMetaData metadata(path);
    if (metadata.isSupported()) {
        metadata.setAttribute(QStringLiteral("ng.pinned"), QString());
    }
    set(path, false);
}

void NgPins::prune()
{
    bool dropped = false;
    for (auto it = m_paths.begin(); it != m_paths.end();) {
        const KFileMetaData::UserMetaData metadata(*it);
        if (!QFileInfo::exists(*it) || !metadata.hasAttribute(QStringLiteral("ng.pinned"))) {
            it = m_paths.erase(it);
            dropped = true;
        } else {
            ++it;
        }
    }
    if (dropped) {
        m_save.start();
    }
}

NgActivity *NgActivity::self()
{
    static NgActivity *instance = new NgActivity();
    return instance;
}

NgActivity::NgActivity()
{
    m_instanceNonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_timer.setInterval(60);
    connect(&m_timer, &QTimer::timeout, this, &NgActivity::tick);
    m_sweep.setInterval(1000);
    connect(&m_sweep, &QTimer::timeout, this, &NgActivity::sweepFamilies);
    QTimer::singleShot(0, this, &NgActivity::loadProcesses);
    // Every Dolphin NG sees the work of the others: each keeps its list in a file of the runtime directory, and reads
    // the others' again whenever one of them changes (a moment later: a file is written in more than one step)
    auto *again = new QTimer(this);
    again->setSingleShot(true);
    again->setInterval(250);
    connect(again, &QTimer::timeout, this, &NgActivity::loadProcesses);
    auto *watcher = new QFileSystemWatcher(this);
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    watcher->addPath(runtime);
    auto follow = [this, watcher, runtime, again] {
        processPdfCancelRequests();
        const QStringList files = QDir(runtime).entryList({QStringLiteral("dolphin-ng-activity-*")}, QDir::Files);
        for (const QString &name : files) {
            const QString path = runtime + QLatin1Char('/') + name;
            if (!watcher->files().contains(path)) {
                watcher->addPath(path);
            }
        }
        again->start();
    };
    connect(watcher, &QFileSystemWatcher::directoryChanged, this, follow);
    connect(watcher, &QFileSystemWatcher::fileChanged, this, follow);
    QTimer::singleShot(0, this, follow);
}

static QString ngActivityStateFile(qint64 owner)
{
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + QStringLiteral("/dolphin-ng-activity-%1").arg(owner);
}

#if defined(Q_OS_UNIX)
// Process start time from /proc/<pid>/stat (field 22): distinguishes a reused PID from the Dolphin that wrote a record.
static QString ngProcessStartStamp(qint64 pid)
{
    if (pid <= 0) {
        return QString();
    }
    QFile file(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    const QByteArray stat = file.readAll();
    const int close = stat.lastIndexOf(')');
    if (close < 0) {
        return QString();
    }
    const QList<QByteArray> fields = stat.mid(close + 2).split(' ');
    return fields.size() > 19 ? QString::fromLatin1(fields.at(19)) : QString();
}
#endif

static QString ngPdfCancelPrefix()
{
    return QStringLiteral("dolphin-ng-cancel-");
}

bool NgActivity::requestRemotePdfCancel(const QUrl &url)
{
    if (!url.isValid()) {
        return false;
    }
    const QString k = key(url);
    const qint64 owner = m_remotePdfOwners.value(k, 0);
    const quint64 requestId = m_remotePdfRequestIds.value(k, 0);
    const QString nonce = m_remotePdfNonces.value(k);
    if (owner <= 0 || requestId == 0 || nonce.isEmpty()) {
        return false; // an older record has no identity to authenticate a request; never signal its pid blindly
    }
    if (::kill(static_cast<pid_t>(owner), 0) != 0) {
        return false;
    }
#if defined(Q_OS_UNIX)
    const QString recordedStart = m_remotePdfOwnerStarts.value(k);
    if (!recordedStart.isEmpty() && ngProcessStartStamp(owner) != recordedStart) {
        return false; // the PID was reused by another process: never address a cancel request to it
    }
#endif
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!QDir().mkpath(runtime)) {
        return false;
    }
    const QString uuid = QUuid::createUuid().toString(QUuid::Id128);
    const QString tempPath = runtime + QStringLiteral("/dolphin-ng-cancelreq-") + uuid;
    QFile temp(tempPath);
    if (!temp.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return false;
    }
    const QByteArray line = QStringList{QStringLiteral("cancel"), QString::number(owner), QString::number(requestId), nonce}.join(QLatin1Char('\t')).toUtf8()
        + '\n';
    if (temp.write(line) != line.size() || !temp.flush()) {
        temp.close();
        QFile::remove(tempPath);
        return false;
    }
    temp.close();
    const QString finalPath = runtime + QLatin1Char('/') + ngPdfCancelPrefix() + QString::number(owner) + QLatin1Char('-') + QString::number(requestId)
        + QLatin1Char('-') + uuid;
    if (!QFile::rename(tempPath, finalPath)) {
        QFile::remove(tempPath);
        return false;
    }
    return true;
}

void NgActivity::processPdfCancelRequests()
{
    const QDir dir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation));
    const QStringList files = dir.entryList({ngPdfCancelPrefix() + QLatin1Char('*')}, QDir::Files);
    for (const QString &name : files) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QStringList fields = QString::fromUtf8(file.readAll()).trimmed().split(QLatin1Char('\t'));
        file.close();
        if (fields.size() < 4 || fields.at(0) != QLatin1String("cancel")) {
            QFile::remove(file.fileName());
            continue;
        }
        bool ownerOk = false, requestOk = false;
        const qint64 owner = fields.at(1).toLongLong(&ownerOk);
        const quint64 requestId = fields.at(2).toULongLong(&requestOk);
        if (!ownerOk || !requestOk) {
            QFile::remove(file.fileName());
            continue;
        }
        if (owner == QCoreApplication::applicationPid()) {
            if (fields.at(3) == m_instanceNonce && requestId > 0) {
                cancelPdfRequest(requestId);
            }
            QFile::remove(file.fileName());
        } else if (owner <= 0 || ::kill(static_cast<pid_t>(owner), 0) != 0
                   || file.fileTime(QFileDevice::FileModificationTime).msecsTo(QDateTime::currentDateTime()) > 5 * 60 * 1000) {
            QFile::remove(file.fileName()); // dead owner or stale request nobody consumed
        }
    }
}

void NgActivity::saveProcesses()
{
    const QString path = ngActivityStateFile(QCoreApplication::applicationPid());
    if (m_pids.isEmpty() && m_taskPids.isEmpty()) {
        QFile::remove(path);
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    // pid, url, label, progress file, whether its results are tied to it, its program, when it started: one line
    // each, tab separated
    for (auto it = m_pids.cbegin(); it != m_pids.cend(); ++it) {
        if (m_links.contains(it.key())) {
            continue; // a child waiting with its parent's pid: it comes back with the parent
        }
        const QStringList fields{QString::number(it.value()), it.key(), m_entries.value(it.key()).text, m_progressFiles.value(it.key()),
                                 m_watched.contains(it.key()) ? QStringLiteral("1") : QStringLiteral("0"), m_programs.value(it.key()),
                                 QString::number(m_entries.value(it.key()).startedAt)};
        file.write(fields.join(QLatin1Char('\t')).toUtf8() + '\n');
    }
    for (auto it = m_taskPids.cbegin(); it != m_taskPids.cend(); ++it) {
        const quint64 requestId = m_activePdfTasks.value(it.key());
        if (!requestId) {
            continue;
        }
        const QString historyId = QStringLiteral("pdf-%1-%2").arg(QCoreApplication::applicationPid()).arg(requestId);
        // PDF work has its own record: another Dolphin NG displays it and waits for it, but only the owner publishes
        // the result and writes its history line (after publication, with the output file), never a child-death guess
        const QStringList fields{QStringLiteral("pdf"),
                                 QString::number(QCoreApplication::applicationPid()),
                                 QString::number(it.value()),
                                 historyId,
                                 it.key(),
                                 m_entries.value(it.key()).text,
                                 m_programs.value(it.key(), QStringLiteral("pdftotext")),
                                 QString::number(m_entries.value(it.key()).startedAt),
                                 m_instanceNonce,
                                 QString::number(requestId),
#if defined(Q_OS_UNIX)
                                 ngProcessStartStamp(QCoreApplication::applicationPid())
#else
                                 QString()
#endif
        };
        file.write(fields.join(QLatin1Char('\t')).toUtf8() + '\n');
    }
    // what the work has made so far, tied to its source: another Dolphin NG did not see those files appear
    // ("link", parent, child: a line an older Dolphin NG skips, its first field is no process)
    for (const auto &[child, parent] : std::as_const(m_links)) {
        if (m_pids.contains(key(parent)) || m_taskPids.contains(key(parent))) {
            file.write(QStringList{QStringLiteral("link"), parent.toString(), child.toString()}.join(QLatin1Char('\t')).toUtf8() + '\n');
        }
    }
}

void NgActivity::loadProcesses()
{
    processPdfCancelRequests();
    // work started by a Dolphin that was closed (or by another window process) and still running
    const QDir dir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation));
    const QStringList files = dir.entryList({QStringLiteral("dolphin-ng-activity-*")}, QDir::Files);
    QSet<QString> seenPdfKeys;
    bool activityChanged = false;
    for (const QString &name : files) {
        const qint64 owner = name.section(QLatin1Char('-'), -1).toLongLong();
        if (owner == QCoreApplication::applicationPid()) {
            continue;
        }
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        file.close();
        bool ownerAlive = owner > 0 && ::kill(static_cast<pid_t>(owner), 0) == 0;
        QString recordedOwnerStart;
        if (ownerAlive) {
            for (const QString &line : lines) {
                const QStringList probe = line.split(QLatin1Char('\t'));
                if (probe.size() >= 11 && probe.at(0) == QLatin1String("pdf")) {
                    recordedOwnerStart = probe.at(10);
                    break;
                }
            }
#if defined(Q_OS_UNIX)
            if (!recordedOwnerStart.isEmpty() && ngProcessStartStamp(owner) != recordedOwnerStart) {
                ownerAlive = false; // PID reused by an unrelated process
            }
#endif
        }
        if (!ownerAlive) {
            QFile::remove(file.fileName()); // its Dolphin is gone: this one takes the list over
        }
        QList<std::pair<QUrl, QUrl>> tied;
        for (const QString &line : lines) {
            const QStringList f = line.split(QLatin1Char('\t'));
            if (f.size() == 3 && f.at(0) == QLatin1String("link")) {
                tied.append({QUrl(f.at(1)), QUrl(f.at(2))});
                continue;
            }
            if (f.size() >= 8 && f.at(0) == QLatin1String("pdf")) {
                if (!ownerAlive) {
                    continue; // no owner to publish or finish this extraction: do not show a stale record
                }
                const QUrl url(f.at(4));
                const qint64 workerPid = f.at(2).toLongLong();
                if (!url.isValid() || workerPid <= 0) {
                    continue;
                }
                const QString k = key(url);
                if (m_activePdfTasks.contains(k)) {
                    continue; // this Dolphin owns the file's work
                }
                const QString nonce = f.value(8);
                quint64 requestId = f.value(9).toULongLong();
                if (!requestId) {
                    // (an older record: its history id still names the request, but it has no nonce to bind it)
                    requestId = f.at(3).section(QLatin1Char('-'), -1).toULongLong();
                }
                seenPdfKeys.insert(k);
                if (m_remotePdfOwners.value(k) == owner && m_remotePdfWorkerPids.value(k) == workerPid
                    && m_remotePdfRequestIds.value(k) == requestId && m_remotePdfNonces.value(k) == nonce) {
                    continue;
                }
                const QString label = f.at(5).isEmpty() ? ngTr("Extract the text", "Estrai il testo") : f.at(5);
                m_remotePdfOwners.insert(k, owner);
                m_remotePdfWorkerPids.insert(k, workerPid);
                m_remotePdfUrls.insert(k, url);
                m_remotePdfRequestIds.insert(k, requestId);
                m_remotePdfNonces.insert(k, nonce);
                m_remotePdfOwnerStarts.insert(k, f.value(10));
                m_programs.insert(k, f.at(6).isEmpty() ? QStringLiteral("pdftotext") : f.at(6));
                m_labels.insert(k, label);
                set(url, -1, label, RemotePdfOwnerToken);
                if (const qint64 started = f.at(7).toLongLong(); started > 0) {
                    m_entries[k].startedAt = started;
                }
                activityChanged = true;
                continue;
            }
            const qint64 pid = f.value(0).toLongLong();
            if (f.size() < 5 || pid <= 0 || ::kill(static_cast<pid_t>(pid), 0) != 0) {
                continue;
            }
            const QUrl url(f.at(1));
            const QString k = key(url);
            if (m_pids.value(k) == pid) {
                continue; // known already: the lists are read again whenever one of them changes
            }
            setUntilProcessEnds(url, pid, f.at(2), f.at(3));
            // (when it started, as the Dolphin NG that started it has it: the history's id is made of it, the same
            // in every Dolphin NG that sees the work end)
            if (const qint64 started = f.value(6).toLongLong(); started > 0) {
                m_entries[k].startedAt = started;
            }
            if (!f.value(5).isEmpty()) {
                m_programs.insert(k, f.at(5)); // (so that the queue of this Dolphin NG waits for it too)
            }
            if (f.at(4) == QLatin1String("1")) {
                watchForChildren(url);
            }
        }
        for (const auto &[parent, child] : std::as_const(tied)) {
            if (m_pids.contains(key(parent)) && !m_links.contains(key(child)) && QFileInfo::exists(child.toLocalFile())) {
                link(parent, child);
            }
        }
    }
    // a PDF record its owner removed is finished (or stopped): clear the remote activity without writing history
    bool remoteEnded = false;
    for (auto it = m_remotePdfOwners.begin(); it != m_remotePdfOwners.end();) {
        const QString k = it.key();
        if (seenPdfKeys.contains(k)) {
            ++it;
            continue;
        }
        const QUrl url = m_remotePdfUrls.take(k);
        m_remotePdfWorkerPids.remove(k);
        m_remotePdfRequestIds.remove(k);
        m_remotePdfNonces.remove(k);
        m_remotePdfOwnerStarts.remove(k);
        m_programs.remove(k);
        m_labels.remove(k);
        m_stopped.remove(k);
        it = m_remotePdfOwners.erase(it);
        removeOwnerView(url, RemotePdfOwnerToken);
        clearIfIdle(url);
        activityChanged = true;
        remoteEnded = true;
    }
    if (remoteEnded) {
        QTimer::singleShot(0, this, &NgActivity::startWaiting);
    }
    if (activityChanged) {
        Q_EMIT changed();
    }
}

QString NgActivity::key(const QUrl &url)
{
    return url.adjusted(QUrl::StripTrailingSlash | QUrl::NormalizePathSegments).toString();
}

void NgActivity::applyOwnerView(const QString &k)
{
    auto viewsIt = m_ownerViews.find(k);
    if (viewsIt == m_ownerViews.end() || viewsIt->isEmpty()) {
        m_entryOwners.remove(k);
        m_ownerViews.remove(k);
        return;
    }
    quint64 visible = 0;
    qint64 newest = -1;
    for (auto it = viewsIt->cbegin(); it != viewsIt->cend(); ++it) {
        if (it.value().order > newest) {
            newest = it.value().order;
            visible = it.key();
        }
    }
    m_entryOwners.insert(k, visible);
    auto entryIt = m_entries.find(k);
    if (entryIt == m_entries.end()) {
        return;
    }
    const OwnerView &view = viewsIt->value(visible);
    const int percent = qBound(-1, view.percent, 100);
    if (entryIt->percent == percent && entryIt->text == view.text) {
        return;
    }
    entryIt->percent = percent;
    entryIt->text = view.text;
    if (!m_timer.isActive()) {
        m_timer.start();
    }
    Q_EMIT changed();
}

void NgActivity::removeOwnerView(const QUrl &url, quint64 token)
{
    if (!url.isValid()) {
        return;
    }
    const QString k = key(url);
    bool removed = false;
    if (auto it = m_ownerViews.find(k); it != m_ownerViews.end()) {
        if (it->remove(token) > 0) {
            removed = true;
        }
        if (it->isEmpty()) {
            m_ownerViews.erase(it);
        }
    }
    if (removed) {
        applyOwnerView(k);
    }
}

void NgActivity::markStopping(const QString &k, quint64 token)
{
    auto viewsIt = m_ownerViews.find(k);
    if (viewsIt != m_ownerViews.end()) {
        if (auto view = viewsIt->find(token); view != viewsIt->end()) {
            view->text = ngTr("Stopping…", "Annullamento…");
            view->percent = -1;
        }
    }
    auto entry = m_entries.find(k);
    if (entry == m_entries.end()) {
        return;
    }
    if (!m_entryOwners.contains(k) || m_entryOwners.value(k) == token || token == 0) {
        entry->text = ngTr("Stopping…", "Annullamento…");
        entry->percent = -1;
        if (!m_timer.isActive()) {
            m_timer.start();
        }
        Q_EMIT changed();
    }
}

void NgActivity::dropEntry(const QString &k)
{
    m_entries.remove(k);
    m_entryOwners.remove(k);
    m_ownerViews.remove(k);
}

void NgActivity::set(const QUrl &url, int percent, const QString &text, quint64 ownerToken)
{
    if (!url.isValid()) {
        return;
    }
    const QString k = key(url);
    const int bounded = qBound(-1, percent, 100);
    OwnerView view;
    view.text = text;
    view.percent = bounded;
    view.order = ++m_ownerOrder;
    m_ownerViews[k].insert(ownerToken, view);
    m_entryOwners.insert(k, ownerToken);
    auto it = m_entries.find(k);
    if (it == m_entries.end()) {
        Entry e;
        e.percent = bounded;
        e.text = text;
        e.startedAt = QDateTime::currentMSecsSinceEpoch();
        m_entries.insert(k, e);
        if (!m_timer.isActive()) {
            m_timer.start();
        }
        Q_EMIT changed();
        return;
    }
    Entry &e = it.value();
    if (!e.startedAt) {
        e.startedAt = QDateTime::currentMSecsSinceEpoch();
    }
    if (e.percent == bounded && e.text == text) {
        return;
    }
    e.percent = bounded;
    e.text = text;
    if (!m_timer.isActive()) {
        m_timer.start();
    }
    Q_EMIT changed();
}

void NgActivity::clear(const QUrl &url)
{
    const QString k = key(url);
    m_cancellers.remove(k);
    bool saved = m_pids.remove(k);
    saved = m_taskPids.remove(k) || saved;
    m_activeProcessIds.remove(k);
    m_activePdfTasks.remove(k);
    m_remotePdfOwners.remove(k);
    m_remotePdfWorkerPids.remove(k);
    m_remotePdfUrls.remove(k);
    m_remotePdfRequestIds.remove(k);
    m_remotePdfNonces.remove(k);
    m_remotePdfOwnerStarts.remove(k);
    m_programs.remove(k);
    m_labels.remove(k);
    if (saved) {
        saveProcesses();
    }
    if (m_entries.contains(k)) {
        dropEntry(k);
        parentDone(k);
        Q_EMIT changed();
    } else {
        m_entryOwners.remove(k);
        m_ownerViews.remove(k);
    }
    // releasing a blocker may unblock queued work (PDF extraction or an ordinary quick action)
    QTimer::singleShot(0, this, &NgActivity::startWaiting);
}

void NgActivity::watchForChildren(const QUrl &parent)
{
    if (parent.isValid()) {
        m_watched.insert(key(parent), parent);
    }
}

void NgActivity::offerNewFile(const QUrl &url)
{
    // a download seen arriving: a file made in the last minutes that says where it was downloaded from (browsers write
    // that when the download is complete). It goes to the history, once
    if (url.isLocalFile()) {
        const QFileInfo info(url.toLocalFile());
        const qint64 now = QDateTime::currentMSecsSinceEpoch(), made = info.lastModified().toMSecsSinceEpoch();
        if (info.isFile() && now - made < 120000 && now - made >= 0) {
            offerRecent(url);
            const KFileMetaData::UserMetaData data(info.absoluteFilePath());
            const QUrl origin = data.isSupported() ? data.originUrl() : QUrl();
            if (origin.isValid() && !origin.host().isEmpty()) {
                Done done;
                done.url = url;
                done.label = ngTr("Download", "Scaricamento");
                done.results = {ngTr("from ", "da ") + (origin.host().startsWith(QLatin1String("www.")) ? origin.host().mid(4) : origin.host())};
                done.startedAt = info.birthTime().isValid() ? info.birthTime().toMSecsSinceEpoch() : made;
                done.endedAt = made;
                addToHistory(QStringLiteral("dl-%1-%2").arg(qHash(info.absoluteFilePath())).arg(made / 1000), done);
            }
        }
    }
    if (m_watched.isEmpty()) {
        return;
    }
    const QUrl folder = url.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash);
    const QString name = url.adjusted(QUrl::StripTrailingSlash).fileName();
    for (const QUrl &parent : std::as_const(m_watched)) {
        if (parent.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash) != folder || key(parent) == key(url)) {
            continue;
        }
        // named after the parent: "Holiday.zip" gives "Holiday", "talk.ogg" gives "talk.txt", "doc.pdf" gives "doc-1.png"
        const QString stem = QFileInfo(parent.fileName()).baseName();
        if (stem.isEmpty() || !name.startsWith(stem)) {
            continue;
        }
        const QChar next = name.size() > stem.size() ? name.at(stem.size()) : QChar();
        if (next.isNull() || next == QLatin1Char('.') || next == QLatin1Char('-') || next == QLatin1Char('_') || next == QLatin1Char(' ') || next == QLatin1Char('(')) {
            link(parent, url);
            return;
        }
    }
}

void NgActivity::offerRecent(const QUrl &url)
{
    // A file that has just appeared in a folder on show (pasted from the clipboard, downloaded, a screenshot, the
    // result of an action) goes to the desktop's recent files, so that the next "Open" dialog has it at hand: the
    // desktop's own list only knows the files some application opened. The files of a second are taken together:
    // a few are somebody's work, many are an extraction or a copy and would only push everything else out
    const QString name = url.fileName();
    static const QStringList unfinished{QStringLiteral(".part"), QStringLiteral(".crdownload"), QStringLiteral(".tmp"), QStringLiteral(".lock"), QStringLiteral("~")};
    if (name.startsWith(QLatin1Char('.')) || std::any_of(unfinished.cbegin(), unfinished.cend(), [&name](const QString &end) {
            return name.endsWith(end, Qt::CaseInsensitive);
        })) {
        return;
    }
    if (m_recentOffered.contains(url)) {
        return;
    }
    m_recentBatch.append(url);
    if (m_recentBatch.size() > 1) {
        return;
    }
    QTimer::singleShot(1000, this, [this] {
        const QList<QUrl> batch = m_recentBatch;
        m_recentBatch.clear();
        if (batch.size() > 12) {
            return;
        }
        if (m_recentOffered.size() > 500) {
            m_recentOffered.clear();
        }
        for (const QUrl &file : batch) {
            if (QFileInfo::exists(file.toLocalFile())) {
                m_recentOffered.insert(file);
                KRecentDocument::add(file, QStringLiteral("org.kde.dolphin"));
            }
        }
    });
}

void NgActivity::link(const QUrl &parent, const QUrl &child)
{
    const QString childKey = key(child), parentKey = key(parent);
    if (childKey == parentKey || m_links.contains(childKey) || m_links.contains(parentKey)) {
        return; // one level only: a child does not get children of its own
    }
    m_links.insert(childKey, {child, parent});
    m_linkedAt.insert(childKey, QDateTime::currentMSecsSinceEpoch());
    // the new file keeps where it came from (the action's name without its trailing dots: "Transcribe…")
    if (child.isLocalFile() && parent.isLocalFile() && ngFileMadeFrom(child.toLocalFile()).isEmpty()) {
        QString action = m_entries.value(parentKey).text;
        while (action.endsWith(QChar(0x2026)) || action.endsWith(QLatin1Char('.'))) {
            action.chop(1);
        }
        ngSetFileMadeFrom(child.toLocalFile(), parent.toLocalFile(), action.trimmed());
        // (an attribute changes neither the file's time nor its size: the facts kept for it are read again)
        NgFacts::instance()->attributesChanged(child.toLocalFile());
    }
    if (!m_sweep.isActive()) {
        m_sweep.start();
    }
    if (!m_timer.isActive()) {
        m_timer.start(); // the new file grows in
    }
    // while the parent is still at work, the new file waits with a turning arc
    if (m_entries.contains(parentKey) && !m_entries.contains(childKey)) {
        const QString waiting = ngTr("On its way…", "In arrivo…");
        if (m_pids.contains(parentKey)) {
            setUntilProcessEnds(child, m_pids.value(parentKey), waiting);
        } else {
            set(child, -1, waiting);
        }
    }
    Q_EMIT linksChanged();
    Q_EMIT changed();
}

void NgActivity::parentDone(const QString &parentKey)
{
    const bool isParent = m_watched.contains(parentKey) || std::any_of(m_links.cbegin(), m_links.cend(), [&](const auto &l) {
        return key(l.second) == parentKey;
    });
    if (!isParent) {
        return;
    }
    // files written at the very end show up a moment later: keep looking for them a few seconds
    QTimer::singleShot(5000, this, [this, parentKey] {
        if (!m_entries.contains(parentKey)) {
            m_watched.remove(parentKey);
        }
    });
    // the end of the tie itself is left to sweepFamilies(), which looks at every family once a second
}

void NgActivity::sweepFamilies()
{
    // a family whose files are all idle (the parent and its children no longer at work) keeps its bubble 30 s,
    // so the result is easy to find; then the bubble fades out and the files go back in order. Checked every
    // second, whatever way the family was made or its work ended
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool removed = false, ended = false;
    // a result that is gone (thrown away, moved elsewhere) is no longer tied to its source: the source alone kept the
    // bubble until the 30 s were over. (Not in its first moments: a program may write a file, remove it and write it again)
    for (auto it = m_links.begin(); it != m_links.end();) {
        if (it->first.isLocalFile() && now - m_linkedAt.value(it.key(), now) > 2000 && !QFileInfo::exists(it->first.toLocalFile())) {
            dropEntry(it.key());
            m_pids.remove(it.key());
            m_linkedAt.remove(it.key());
            it = m_links.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    QSet<QString> parents;
    for (const auto &l : std::as_const(m_links)) {
        parents.insert(key(l.second));
    }
    for (const QString &parentKey : std::as_const(parents)) {
        // busy only while something is really at work: the parent's process (or job) or a child's process.
        // Being watched for late files does not count (the 30 s below cover them), and a process that is gone
        // ends its mark here too, whatever happened to the polling in tick()
        auto alive = [this, &ended](const QString &k) {
            if (!m_pids.contains(k)) {
                return false;
            }
            if (::kill(static_cast<pid_t>(m_pids.value(k)), 0) == 0) {
                return true;
            }
            // (gone: ended here as in tick(), whichever of the two sees it first)
            processEnded(k, m_pids.take(k));
            ended = true;
            Q_EMIT changed();
            return false;
        };
        bool busy = m_pids.contains(parentKey) ? alive(parentKey) : (m_entries.contains(parentKey) || m_cancellers.contains(parentKey));
        for (auto it = m_links.cbegin(); it != m_links.cend() && !busy; ++it) {
            busy = key(it->second) == parentKey && alive(it.key());
        }
        if (!busy && m_watched.contains(parentKey) && now - m_idleSince.value(parentKey, now) >= 10000) {
            m_watched.remove(parentKey); // late files had their chance
        }
        if (busy) {
            m_idleSince.remove(parentKey);
            m_fadingSince.remove(parentKey);
            continue;
        }
        const qint64 idle = m_idleSince.value(parentKey, 0);
        if (!idle) {
            m_idleSince.insert(parentKey, now);
        } else if (!m_fadingSince.contains(parentKey) && now - idle >= 30000) {
            m_fadingSince.insert(parentKey, now);
            if (!m_timer.isActive()) {
                m_timer.start(); // repaints while it fades
            }
        } else if (m_fadingSince.contains(parentKey) && now - m_fadingSince.value(parentKey) >= 520) {
            m_fadingSince.remove(parentKey);
            m_idleSince.remove(parentKey);
            for (auto it = m_links.begin(); it != m_links.end();) {
                if (key(it->second) == parentKey) {
                    dropEntry(it.key());
                    m_linkedAt.remove(it.key());
                    it = m_links.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
        }
    }
    if (ended) {
        saveProcesses();
        startWaiting();
    }
    if (m_links.isEmpty()) {
        m_sweep.stop();
        m_idleSince.clear();
        m_fadingSince.clear();
    }
    if (removed) {
        Q_EMIT linksChanged();
        Q_EMIT changed();
    }
}

qreal NgActivity::fading(const QUrl &url) const
{
    if (m_fadingSince.isEmpty()) {
        return 1;
    }
    const QString family = familyOf(url);
    const qint64 since = m_fadingSince.value(family, 0);
    return since ? qBound<qreal>(0, 1 - (QDateTime::currentMSecsSinceEpoch() - since) / 500.0, 1) : 1;
}

QUrl NgActivity::parentOf(const QUrl &child) const
{
    return m_links.isEmpty() ? QUrl() : m_links.value(key(child)).second;
}

QString NgActivity::familyOf(const QUrl &url) const
{
    if (m_links.isEmpty()) {
        return QString();
    }
    const QString k = key(url);
    const auto it = m_links.constFind(k);
    if (it != m_links.cend()) {
        return key(it->second);
    }
    for (const auto &l : m_links) {
        if (key(l.second) == k) {
            return k;
        }
    }
    return QString();
}

QList<std::pair<QUrl, QUrl>> NgActivity::links() const
{
    return m_links.values();
}

bool NgActivity::hasLinks() const
{
    return !m_links.isEmpty();
}

bool NgActivity::contains(const QUrl &url) const
{
    return !m_entries.isEmpty() && m_entries.contains(key(url));
}

NgActivity::Entry NgActivity::entry(const QUrl &url) const
{
    return m_entries.value(key(url));
}

bool NgActivity::isEmpty() const
{
    return m_entries.isEmpty();
}

void NgActivity::setUntilProcessEnds(const QUrl &url, qint64 pid, const QString &text, const QString &progressFile)
{
    set(url, -1, text);
    m_pids.insert(key(url), pid);
    if (!progressFile.isEmpty()) {
        m_progressFiles.insert(key(url), progressFile);
    }
    saveProcesses();
}

void NgActivity::setFamilyColour(const QString &family, const QColor &colour)
{
    if (m_familyColours.value(family) != colour) {
        m_familyColours.insert(family, colour);
        Q_EMIT changed(); // the other pieces of the bubble take it
    }
}

QColor NgActivity::familyColour(const QString &family) const
{
    return m_familyColours.value(family);
}

void NgActivity::setHoveredStop(const QUrl &url)
{
    const QString k = url.isValid() ? key(url) : QString();
    if (k != m_hoveredStop) {
        m_hoveredStop = k;
        Q_EMIT changed();
    }
}

bool NgActivity::isStopHovered(const QUrl &url) const
{
    return !m_hoveredStop.isEmpty() && m_hoveredStop == key(url);
}

bool NgActivity::canCancel(const QUrl &url) const
{
    const QString k = key(url);
    const bool waiting = std::any_of(m_queue.cbegin(), m_queue.cend(), [&k](const Waiting &job) {
        return key(job.url) == k;
    });
    return m_entries.contains(k) && !m_links.contains(k)
        && (m_pids.contains(k) || m_cancellers.contains(k) || m_remotePdfOwners.contains(k) || waiting);
}

static QString ngHistoryFile()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir + QStringLiteral("/ng-history.tsv");
}

void NgActivity::remember(const QString &k, qint64 pid, const QString &taskId, const QString &extraResult)
{
    // one line for each ended work: id, started, ended, stopped, label, url, results. Every Dolphin NG sees the work
    // end: the id (the process and when it started) keeps it to one line
    const Entry entry = m_entries.value(k);
    QString label = m_labels.value(k, entry.text);
    while (label.endsWith(QChar(0x2026)) || label.endsWith(QLatin1Char('.'))) {
        label.chop(1);
    }
    QStringList results;
    for (auto it = m_links.cbegin(); it != m_links.cend(); ++it) {
        if (key(it->second) == k) {
            results.append(it->first.fileName());
        }
    }
    if (!extraResult.isEmpty()) {
        const QString name = QFileInfo(extraResult).fileName();
        if (!name.isEmpty() && !results.contains(name)) {
            results.append(name);
        }
    }
    const QString id = !taskId.isEmpty() ? taskId : QStringLiteral("%1-%2").arg(pid).arg(entry.startedAt / 1000);
    QFile file(ngHistoryFile());
    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray known = file.readAll();
        file.close();
        const QByteArray mark = id.toUtf8() + '\t';
        const QByteArray later = QByteArray("\n").append(mark);
        if (known.startsWith(mark) || known.contains(later)) {
            return;
        }
    }
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return;
    }
    const QStringList fields{id, QString::number(entry.startedAt), QString::number(QDateTime::currentMSecsSinceEpoch()), m_stopped.remove(k) ? QStringLiteral("1") : QStringLiteral("0"),
                             label.simplified(), k, results.join(QLatin1Char('|'))};
    file.write(fields.join(QLatin1Char('\t')).toUtf8() + '\n');
}

void NgActivity::addToHistory(const QString &id, const Done &done)
{
    QFile file(ngHistoryFile());
    const QByteArray mark = id.toUtf8() + '\t';
    if (file.open(QIODevice::ReadOnly)) {
        const QByteArray known = file.readAll();
        file.close();
        const QByteArray later = QByteArray("\n").append(mark);
        if (known.startsWith(mark) || known.contains(later)) {
            return;
        }
    }
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return;
    }
    const QStringList fields{id, QString::number(done.startedAt), QString::number(done.endedAt), done.stopped ? QStringLiteral("1") : QStringLiteral("0"), done.label.simplified() /* (no tab or new line from a translation: they part the fields) */, key(done.url),
                             done.results.join(QLatin1Char('|')), done.where.toString()};
    file.write(fields.join(QLatin1Char('\t')).toUtf8() + '\n');
    file.close();
    Q_EMIT changed();
}

QList<NgActivity::Done> NgActivity::history(int limit)
{
    // (read again only when the file changed: the jobs' list asks at every step of a turning arc)
    static QList<Done> all;
    static qint64 stamp = -1, size = -1;
    const QFileInfo info(ngHistoryFile());
    const qint64 nowStamp = info.exists() ? info.lastModified().toMSecsSinceEpoch() : 0, nowSize = info.exists() ? info.size() : 0;
    if (nowStamp != stamp || nowSize != size) {
        stamp = nowStamp;
        size = nowSize;
        all.clear();
        QFile file(info.filePath());
        if (file.open(QIODevice::ReadOnly)) {
            const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
                const QStringList f = it->split(QLatin1Char('\t'));
                if (f.size() < 7) {
                    continue;
                }
                Done done;
                done.id = f.at(0);
                done.startedAt = f.at(1).toLongLong();
                done.endedAt = f.at(2).toLongLong();
                done.stopped = f.at(3) == QLatin1String("1");
                done.label = f.at(4);
                done.url = QUrl(f.at(5));
                done.results = f.at(6).split(QLatin1Char('|'), Qt::SkipEmptyParts);
                done.where = QUrl(f.value(7));
                all.append(done);
            }
        }
    }
    return all.mid(0, limit);
}

void NgActivity::clearHistory()
{
    QFile::remove(ngHistoryFile());
}

QList<NgActivity::Job> NgActivity::jobs() const
{
    QList<Job> running, waiting;
    for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it) {
        if (m_links.contains(it.key()) || (!m_pids.contains(it.key()) && !m_programs.contains(it.key()))) {
            continue; // a result waiting with its source, or a copy or a move (those have Plasma's own list)
        }
        QString label = m_labels.value(it.key(), it->text);
        while (label.endsWith(QChar(0x2026)) || label.endsWith(QLatin1Char('.'))) {
            label.chop(1);
        }
        const quint64 id = m_activePdfTasks.value(it.key(), m_activeProcessIds.value(it.key(), 0));
        running.append({QUrl(it.key()), label, it->percent, it->startedAt, false, true, id});
    }
    std::sort(running.begin(), running.end(), [](const Job &a, const Job &b) {
        return a.startedAt < b.startedAt;
    });
    for (const Waiting &job : m_queue) {
        waiting.append({job.url, job.label, -1, 0, true, true, job.requestId});
    }
    return running + waiting;
}

bool NgActivity::start(const QUrl &url, const QString &label, const QString &program, const QStringList &arguments, const QString &folder)
{
    Waiting job{url, label, program, folder, arguments, {}};
    job.requestId = ++m_requestSeq;
    // in parallel (the default): started at once. One at a time (the settings' "JOBS_SERIES"): it waits while any
    // quick action is at work, of this Dolphin NG or of another
    // A file takes one action at a time, in either way: a second one waits for the first, which keeps the file's
    // entry (the file shows the work going on; the one waiting is in the jobs' list)
    const bool fileBusy = m_pids.contains(key(url)) || m_cancellers.contains(key(url)) || m_remotePdfOwners.contains(key(url));
    if (fileBusy || (ngSetting("JOBS_SERIES") == QLatin1String("1") && !m_programs.isEmpty())) {
        m_queue.append(job);
        if (!fileBusy) {
            set(url, -1, ngTr("Queued", "In coda"));
        }
        return true;
    }
    return launch(job);
}

void NgActivity::startWaiting()
{
    // one at a time: the next when nothing is at work; switched back to parallel meanwhile: all that waits
    const bool series = ngSetting("JOBS_SERIES") == QLatin1String("1");
    for (int i = 0; i < m_queue.count();) {
        if (series && !m_programs.isEmpty()) {
            break;
        }
        if (m_pids.contains(key(m_queue.at(i).url)) || m_cancellers.contains(key(m_queue.at(i).url)) || m_remotePdfOwners.contains(key(m_queue.at(i).url))) {
            ++i; // (its file is still at work on another action)
            continue;
        }
        const Waiting job = m_queue.takeAt(i);
        dropEntry(key(job.url)); // (its "queued" entry: the work starts with a fresh one)
        if (!launch(job)) {
            // (nobody waits for the answer any more: the history says it did not start)
            Done failed;
            failed.url = job.url;
            failed.label = job.label + ngTr(" (could not start)", " (non avviata)");
            failed.startedAt = failed.endedAt = QDateTime::currentMSecsSinceEpoch();
            failed.stopped = true;
            addToHistory(QStringLiteral("no-%1-%2").arg(QCoreApplication::applicationPid()).arg(job.requestId ? job.requestId : failed.endedAt), failed);
            Q_EMIT changed();
        }
    }
}

bool NgActivity::launch(const Waiting &job)
{
    if (job.customLaunch) {
        return job.customLaunch();
    }
    // detached, so a long job (a transcription) goes on if Dolphin is closed; the file shows it is busy with this
    // action until the process is gone. A program that knows how far it is can write the percentage to
    // $NG_PROGRESS_FILE (ng-transcribe does)
    static int count = 0;
    const QString progressFile = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation)
        + QStringLiteral("/dolphin-ng-progress-%1-%2").arg(QCoreApplication::applicationPid()).arg(++count);
    QProcess process;
    // through ng-job, when there: Plasma shows the work (with its percentage and a stop button) in the notifications
    // and on the Dolphin NG icon, also after Dolphin NG is closed
    static const QString jobRunner = [] {
        QString p = QStandardPaths::findExecutable(QStringLiteral("ng-job"));
        const QString local = QDir::homePath() + QStringLiteral("/.local/bin/ng-job");
        return p.isEmpty() && QFileInfo(local).isExecutable() ? local : p;
    }();
    if (jobRunner.isEmpty()) {
        process.setProgram(job.program);
        process.setArguments(job.arguments);
    } else {
        process.setProgram(jobRunner);
        process.setArguments(QStringList{QStringLiteral("--title"), job.label, QStringLiteral("--file"), job.url.toLocalFile(), QStringLiteral("--"), job.program} + job.arguments);
    }
    process.setWorkingDirectory(job.folder);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("NG_PROGRESS_FILE"), progressFile);
    process.setProcessEnvironment(environment);
    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        return false;
    }
    m_programs.insert(key(job.url), job.program);
    m_labels.insert(key(job.url), job.label);
    if (job.requestId) {
        m_activeProcessIds.insert(key(job.url), job.requestId);
    }
    setUntilProcessEnds(job.url, pid, job.label + QChar(0x2026), progressFile);
    // what it makes (named after it, in the same folder) is tied to it and shown next to it
    watchForChildren(job.url);
    return true;
}

namespace
{
QString ngResolvePdfTextProgram(const QString &programPath, const QString &folder)
{
    const QString wanted = programPath.isEmpty() ? QStringLiteral("pdftotext") : programPath;
    if (!wanted.contains(QLatin1Char('/'))) {
        return QStandardPaths::findExecutable(wanted);
    }
    QString path = wanted;
    if (QDir::isRelativePath(path) && !folder.isEmpty()) {
        path = QDir(folder).filePath(path);
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile() || !info.isExecutable()) {
        return QString();
    }
    return info.absoluteFilePath();
}

QString ngPdfOutputName(const QString &base, int i)
{
    const QString stem = i == 0 ? base : i == 1 ? QStringLiteral("%1 (text)").arg(base) : QStringLiteral("%1 (text %2)").arg(base).arg(i);
    return stem + QStringLiteral(".txt");
}

bool ngValidPdfOutputName(const QString &name)
{
    return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") && !name.contains(QLatin1Char('/'))
        && !name.contains(QLatin1Char('\\')) && !name.contains(QChar(0));
}

QString ngPdfOutputCandidateName(const QString &base, const QString &requestedName, int i)
{
    if (requestedName.isEmpty() || !ngValidPdfOutputName(requestedName)) {
        return ngPdfOutputName(base, i);
    }
    if (i == 0) {
        return requestedName;
    }
    const int dot = requestedName.lastIndexOf(QLatin1Char('.'));
    const QString stem = dot > 0 ? requestedName.left(dot) : requestedName;
    const QString ext = dot > 0 ? requestedName.mid(dot) : QString();
    const QString suffix = i == 1 ? QStringLiteral(" (text)") : QStringLiteral(" (text %1)").arg(i);
    return stem + suffix + ext;
}

struct NgPdfSourceIdentity {
    bool valid = false;
#if defined(Q_OS_UNIX)
    dev_t fileDev = 0;
    ino_t fileIno = 0;
    dev_t dirDev = 0;
    ino_t dirIno = 0;
#else
    QString canonicalFile;
    QString canonicalDir;
#endif
};

NgPdfSourceIdentity captureSourceIdentity(const QString &inputPath, const QString &folder)
{
    NgPdfSourceIdentity identity;
#if defined(Q_OS_UNIX)
    struct stat fileStatus, dirStatus;
    if (::stat(QFile::encodeName(inputPath).constData(), &fileStatus) == 0 && ::stat(QFile::encodeName(folder).constData(), &dirStatus) == 0) {
        identity.valid = true;
        identity.fileDev = fileStatus.st_dev;
        identity.fileIno = fileStatus.st_ino;
        identity.dirDev = dirStatus.st_dev;
        identity.dirIno = dirStatus.st_ino;
    }
#else
    identity.canonicalFile = QFileInfo(inputPath).canonicalFilePath();
    identity.canonicalDir = QFileInfo(folder).canonicalFilePath();
    identity.valid = !identity.canonicalFile.isEmpty() && !identity.canonicalDir.isEmpty();
#endif
    return identity;
}

#if !defined(Q_OS_UNIX)
bool sourceIdentityMatches(const QString &inputPath, const QString &folder, const NgPdfSourceIdentity &identity)
{
    if (!identity.valid) {
        return false;
    }
    return QFileInfo(inputPath).canonicalFilePath() == identity.canonicalFile && QFileInfo(folder).canonicalFilePath() == identity.canonicalDir;
}
#endif

struct NgPdfTaskState {
    QUrl url;
    QString label;
    QString inputPath;
    QString folder;
    QString programPath;
    QStringList pdfArguments;
    QString pdfOutputName;
    bool pdfArgumentsExplicit = false;
    QString tempPath;
    qint64 startedAt = 0;
    quint64 requestId = 0;
    quint64 cancelToken = 0;
    NgPdfSourceIdentity sourceIdentity;
    QPointer<QProcess> process;
    QPointer<QObject> context;
    QMetaObject::Connection contextConnection;
    std::shared_ptr<QTemporaryDir> tempDir;
    std::function<void(const QString &, const QString &)> done;
    bool finished = false;
    bool publishing = false;
    bool stopRequested = false;
    bool stopAsUser = true;
    QString stopError;
    std::shared_ptr<std::atomic<bool>> publishCancel;
};

enum class NgPdfPublishFailure { None, Cancelled, SourceChanged, SaveFailed };

struct NgPdfPublishInput {
    QString inputPath;
    QString folder;
    QString tempPath;
    QString outputName;
    NgPdfSourceIdentity identity;
    std::shared_ptr<std::atomic<bool>> cancel;
};

struct NgPdfPublishedFile {
    QString path;
#if defined(Q_OS_UNIX)
    int dirFd = -1;
    QByteArray name;
    dev_t fileDev = 0;
    ino_t fileIno = 0;
    ~NgPdfPublishedFile()
    {
        release();
    }
    void release()
    {
        if (dirFd >= 0) {
            ::close(dirFd);
            dirFd = -1;
        }
    }
    bool rollback()
    {
        if (dirFd < 0 || name.isEmpty()) {
            release();
            return false;
        }
        // only the inode this publication created may be removed, through the directory handle it was made in:
        // a replacement at the same name (or in a replacement parent folder) is never touched
        struct stat current;
        const bool removed = ::fstatat(dirFd, name.constData(), &current, AT_SYMLINK_NOFOLLOW) == 0 && current.st_dev == fileDev
            && current.st_ino == fileIno && ::unlinkat(dirFd, name.constData(), 0) == 0;
        release();
        return removed;
    }
#else
    bool rollback()
    {
        release();
        if (path.isEmpty()) {
            return false;
        }
        const bool removed = QFile::remove(path);
        path.clear();
        return removed;
    }
    void release() {}
#endif
};

struct NgPdfPublishResult {
    NgPdfPublishFailure failure = NgPdfPublishFailure::None;
    QString path;
    std::shared_ptr<NgPdfPublishedFile> owner; // unpublished/rolled back only through this identity
};

#if defined(Q_OS_UNIX)
NgPdfPublishResult ngPublishPdfTextUnix(const NgPdfPublishInput &input)
{
    NgPdfPublishResult result;
    auto cancelled = [&input] {
        return input.cancel && input.cancel->load();
    };
    if (cancelled()) {
        result.failure = NgPdfPublishFailure::Cancelled;
        return result;
    }
    const int dirFd = ::open(QFile::encodeName(input.folder).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd < 0) {
        result.failure = NgPdfPublishFailure::SourceChanged;
        return result;
    }
    struct stat dirStatus;
    if (::fstat(dirFd, &dirStatus) != 0 || dirStatus.st_dev != input.identity.dirDev || dirStatus.st_ino != input.identity.dirIno) {
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SourceChanged;
        return result;
    }
    const QFileInfo inputInfo(input.inputPath);
    const QByteArray sourceName = QFile::encodeName(inputInfo.fileName());
    auto sourceMatches = [&] {
        struct stat fileStatus;
        return ::fstatat(dirFd, sourceName.constData(), &fileStatus, 0) == 0 && fileStatus.st_dev == input.identity.fileDev && fileStatus.st_ino == input.identity.fileIno;
    };
    auto folderMatches = [&] {
        struct stat dirNow;
        return ::stat(QFile::encodeName(input.folder).constData(), &dirNow) == 0 && dirNow.st_dev == input.identity.dirDev && dirNow.st_ino == input.identity.dirIno;
    };
    if (!sourceMatches()) {
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SourceChanged;
        return result;
    }
    // unpublished text is written to a private temporary name in the same directory; only a complete, verified file is
    // linked to a public name, atomically and without replacing an existing destination
    static std::atomic<quint64> tempSeq{0};
    QByteArray tempName;
    int outFd = -1;
    struct stat outStatus {};
    bool outHasStatus = false;
    for (int attempt = 0; attempt < 100; ++attempt) {
        const QString temp = QStringLiteral(".dolphin-ng-publish-%1-%2").arg(QCoreApplication::applicationPid()).arg(++tempSeq);
        const QByteArray bytes = QFile::encodeName(temp);
        const int fd = ::openat(dirFd, bytes.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
        if (fd >= 0) {
            tempName = bytes;
            outFd = fd;
            break;
        }
        if (errno == EEXIST || errno == ELOOP) {
            continue;
        }
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    if (outFd < 0) {
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    if (::fstat(outFd, &outStatus) == 0) {
        outHasStatus = true;
    } else {
        // without the descriptor's identity the temporary name cannot be removed safely: it may already be
        // somebody else's file, so leave it rather than deleting an unverified path
        ::close(outFd);
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    auto removeTempOwned = [&] {
        if (!outHasStatus || tempName.isEmpty()) {
            return;
        }
        struct stat current;
        if (::fstatat(dirFd, tempName.constData(), &current, AT_SYMLINK_NOFOLLOW) == 0 && current.st_dev == outStatus.st_dev
            && current.st_ino == outStatus.st_ino) {
            ::unlinkat(dirFd, tempName.constData(), 0);
        }
    };
    // the unpublished staging name is private (no group/other access) while the text is being written
    const mode_t finalMode = outStatus.st_mode & 0777;
    if (::fchmod(outFd, finalMode & 0700) != 0) {
        removeTempOwned();
        ::close(outFd);
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    bool ok = true;
    bool wasCancelled = false;
    const int inFd = ::open(QFile::encodeName(input.tempPath).constData(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) {
        ok = false;
    } else {
        char buffer[65536];
        for (;;) {
            if (cancelled()) {
                wasCancelled = true;
                break;
            }
            const ssize_t got = ::read(inFd, buffer, sizeof(buffer));
            if (got == 0) {
                break;
            }
            if (got < 0) {
                if (errno == EINTR) {
                    continue;
                }
                ok = false;
                break;
            }
            ssize_t written = 0;
            while (written < got) {
                const ssize_t put = ::write(outFd, buffer + written, static_cast<size_t>(got - written));
                if (put < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    ok = false;
                    break;
                }
                if (put == 0) {
                    ok = false;
                    break;
                }
                written += put;
            }
            if (!ok) {
                break;
            }
        }
        ::close(inFd);
    }
    auto failTemp = [&](NgPdfPublishFailure failure) {
        if (outFd >= 0) {
            ::close(outFd);
            outFd = -1;
        }
        removeTempOwned();
        ::close(dirFd);
        result.failure = failure;
        return result;
    };
    if (wasCancelled) {
        return failTemp(NgPdfPublishFailure::Cancelled);
    }
    if (!ok) {
        return failTemp(NgPdfPublishFailure::SaveFailed);
    }
    if (!sourceMatches()) {
        return failTemp(NgPdfPublishFailure::SourceChanged);
    }
    if (cancelled()) {
        return failTemp(NgPdfPublishFailure::Cancelled);
    }
    if (!folderMatches()) {
        return failTemp(NgPdfPublishFailure::SourceChanged);
    }
    // complete text; keep the temporary file private (owner-only) while it is unpublished and link it atomically
    // at a free name; the public mode is applied through the descriptor only after the non-replacing install
    const QString base = inputInfo.completeBaseName().isEmpty() ? QStringLiteral("document") : inputInfo.completeBaseName();
    QByteArray publishedBytes;
    QString publishedName;
    struct stat publishedStatus = outStatus;
    for (int i = 0; i < 10000; ++i) {
        if (cancelled()) {
            return failTemp(NgPdfPublishFailure::Cancelled);
        }
        if (!sourceMatches()) {
            return failTemp(NgPdfPublishFailure::SourceChanged);
        }
        if (!folderMatches()) {
            return failTemp(NgPdfPublishFailure::SourceChanged);
        }
        const QString name = ngPdfOutputCandidateName(base, input.outputName, i);
        if (!ngValidPdfOutputName(name)) {
            continue;
        }
        const QByteArray nameBytes = QFile::encodeName(name);
        if (::linkat(dirFd, tempName.constData(), dirFd, nameBytes.constData(), 0) == 0) {
            publishedBytes = nameBytes;
            publishedName = name;
            publishedStatus = outStatus;
            break;
        }
        const int linkErrno = errno;
        if (linkErrno == EEXIST || linkErrno == ELOOP) {
            continue;
        }
        if (linkErrno == EOPNOTSUPP || linkErrno == EPERM || linkErrno == ENOSYS || linkErrno == EXDEV) {
            // Filesystems without hard links (vfat/exFAT, some FUSE mounts): copy the completed text into an
            // exclusively created destination and remember its own inode for all later ownership checks.
            const int srcFd = ::openat(dirFd, tempName.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            if (srcFd < 0) {
                return failTemp(NgPdfPublishFailure::SaveFailed);
            }
            const int dstFd = ::openat(dirFd, nameBytes.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (dstFd < 0) {
                const int dstErrno = errno;
                ::close(srcFd);
                if (dstErrno == EEXIST || dstErrno == ELOOP) {
                    continue;
                }
                return failTemp(NgPdfPublishFailure::SaveFailed);
            }
            struct stat dstStatus {};
            if (::fstat(dstFd, &dstStatus) != 0) {
                ::close(dstFd);
                ::close(srcFd);
                return failTemp(NgPdfPublishFailure::SaveFailed);
            }
            auto removeDstOwned = [&] {
                struct stat current;
                if (::fstatat(dirFd, nameBytes.constData(), &current, AT_SYMLINK_NOFOLLOW) == 0 && current.st_dev == dstStatus.st_dev
                    && current.st_ino == dstStatus.st_ino) {
                    ::unlinkat(dirFd, nameBytes.constData(), 0);
                }
            };
            bool copyOk = true;
            char copyBuffer[65536];
            for (;;) {
                if (cancelled()) {
                    copyOk = false;
                    break;
                }
                const ssize_t got = ::read(srcFd, copyBuffer, sizeof(copyBuffer));
                if (got == 0) {
                    break;
                }
                if (got < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    copyOk = false;
                    break;
                }
                ssize_t putTotal = 0;
                while (putTotal < got) {
                    const ssize_t put = ::write(dstFd, copyBuffer + putTotal, static_cast<size_t>(got - putTotal));
                    if (put < 0) {
                        if (errno == EINTR) {
                            continue;
                        }
                        copyOk = false;
                        break;
                    }
                    if (put == 0) {
                        copyOk = false;
                        break;
                    }
                    putTotal += put;
                }
                if (!copyOk) {
                    break;
                }
            }
            ::close(srcFd);
            if (!copyOk) {
                ::close(dstFd);
                removeDstOwned();
                return failTemp(cancelled() ? NgPdfPublishFailure::Cancelled : NgPdfPublishFailure::SaveFailed);
            }
            if (::close(dstFd) != 0) {
                removeDstOwned();
                return failTemp(NgPdfPublishFailure::SaveFailed);
            }
            publishedBytes = nameBytes;
            publishedName = name;
            publishedStatus = dstStatus;
            break;
        }
        return failTemp(NgPdfPublishFailure::SaveFailed);
    }
    if (publishedBytes.isEmpty()) {
        return failTemp(NgPdfPublishFailure::SaveFailed);
    }
    auto removePublishedOwned = [&] {
        struct stat current;
        if (!publishedBytes.isEmpty() && ::fstatat(dirFd, publishedBytes.constData(), &current, AT_SYMLINK_NOFOLLOW) == 0
            && current.st_dev == publishedStatus.st_dev && current.st_ino == publishedStatus.st_ino) {
            ::unlinkat(dirFd, publishedBytes.constData(), 0);
        }
    };
    if (publishedStatus.st_dev == outStatus.st_dev && publishedStatus.st_ino == outStatus.st_ino) {
        if (::fchmod(outFd, finalMode) != 0) {
            removePublishedOwned();
            return failTemp(NgPdfPublishFailure::SaveFailed);
        }
    } else {
        const int fd = ::openat(dirFd, publishedBytes.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        struct stat current {};
        if (fd < 0 || ::fstat(fd, &current) != 0 || current.st_dev != publishedStatus.st_dev || current.st_ino != publishedStatus.st_ino
            || ::fchmod(fd, finalMode) != 0) {
            if (fd >= 0) {
                ::close(fd);
            }
            removePublishedOwned();
            return failTemp(NgPdfPublishFailure::SaveFailed);
        }
        ::close(fd);
    }
    if (::close(outFd) != 0) {
        outFd = -1;
        removePublishedOwned();
        return failTemp(NgPdfPublishFailure::SaveFailed);
    }
    outFd = -1;
    // the private temporary name is no longer needed: the public name is the same verified inode
    struct stat tempNow;
    const bool tempRemoved = ::fstatat(dirFd, tempName.constData(), &tempNow, AT_SYMLINK_NOFOLLOW) == 0 && tempNow.st_dev == outStatus.st_dev
        && tempNow.st_ino == outStatus.st_ino && ::unlinkat(dirFd, tempName.constData(), 0) == 0;
    if (!tempRemoved) {
        removeTempOwned();
        removePublishedOwned();
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    tempName.clear();
    // optional test delay between the atomic installation and the final identity check/acknowledgement
    const int delay = qEnvironmentVariableIntValue("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS");
    if (delay > 0) {
        QThread::msleep(static_cast<unsigned long>(qMin(delay, 10000)));
    }
    if (!sourceMatches()) {
        removePublishedOwned();
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SourceChanged;
        return result;
    }
    if (cancelled()) {
        removePublishedOwned();
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::Cancelled;
        return result;
    }
    if (!folderMatches()) {
        removePublishedOwned();
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SourceChanged;
        return result;
    }
    struct stat published;
    if (::fstatat(dirFd, publishedBytes.constData(), &published, AT_SYMLINK_NOFOLLOW) != 0 || published.st_dev != publishedStatus.st_dev
        || published.st_ino != publishedStatus.st_ino) {
        // the destination is now somebody else's file: do not remove it
        ::close(dirFd);
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    // optional test delay after the final identity check and before the acknowledgement reaches the owner
    const int ackDelay = qEnvironmentVariableIntValue("DOLPHIN_NG_PDFTOTEXT_PUBLISH_ACK_DELAY_MS");
    if (ackDelay > 0) {
        QThread::msleep(static_cast<unsigned long>(qMin(ackDelay, 10000)));
    }
    auto owner = std::make_shared<NgPdfPublishedFile>();
    owner->path = QDir(input.folder).filePath(publishedName);
    owner->dirFd = dirFd;
    owner->name = publishedBytes;
    owner->fileDev = publishedStatus.st_dev;
    owner->fileIno = publishedStatus.st_ino;
    result.path = owner->path;
    result.owner = owner;
    return result; // dirFd is owned by the result now
}
#else
NgPdfPublishResult ngPublishPdfTextPortable(const NgPdfPublishInput &input)
{
    // Qt's file API has no directory handles here: open the input first, create the output exclusively, then check
    // the source and folder again and remove only the output this call created if either changed while copying.
    NgPdfPublishResult result;
    auto cancelled = [&input] {
        return input.cancel && input.cancel->load();
    };
    if (cancelled()) {
        result.failure = NgPdfPublishFailure::Cancelled;
        return result;
    }
    if (!sourceIdentityMatches(input.inputPath, input.folder, input.identity)) {
        result.failure = NgPdfPublishFailure::SourceChanged;
        return result;
    }
    QFile in(input.tempPath);
    if (!in.open(QIODevice::ReadOnly)) {
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    const QFileInfo inputInfo(input.inputPath);
    const QString base = inputInfo.completeBaseName().isEmpty() ? QStringLiteral("document") : inputInfo.completeBaseName();
    const QString folder = QDir(input.folder).absolutePath();
    QFile out;
    bool created = false;
    for (int i = 0; i < 10000; ++i) {
        const QString name = ngPdfOutputCandidateName(base, input.outputName, i);
        if (!ngValidPdfOutputName(name)) {
            continue;
        }
        const QString dest = folder + QLatin1Char('/') + name;
        out.setFileName(dest);
        if (out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            created = true;
            break;
        }
    }
    if (!created || !out.isOpen()) {
        // another file now holds every candidate name (or none could be created): never remove one, it is not ours
        result.failure = NgPdfPublishFailure::SaveFailed;
        return result;
    }
    bool ok = true;
    char buffer[65536];
    for (;;) {
        if (cancelled()) {
            result.failure = NgPdfPublishFailure::Cancelled;
            ok = false;
            break;
        }
        const qint64 got = in.read(buffer, sizeof(buffer));
        if (got == 0) {
            break;
        }
        if (got < 0 || out.write(buffer, got) != got) {
            ok = false;
            break;
        }
    }
    in.close();
    out.close();
    if (!ok) {
        out.remove(); // created exclusively above
        if (result.failure == NgPdfPublishFailure::None) {
            result.failure = NgPdfPublishFailure::SaveFailed;
        }
        return result;
    }
    if (!sourceIdentityMatches(input.inputPath, input.folder, input.identity) || cancelled()) {
        out.remove(); // created exclusively above
        result.failure = cancelled() ? NgPdfPublishFailure::Cancelled : NgPdfPublishFailure::SourceChanged;
        return result;
    }
    auto owner = std::make_shared<NgPdfPublishedFile>();
    owner->path = out.fileName();
    result.path = owner->path;
    result.owner = owner;
    return result;
}
#endif

NgPdfPublishResult ngPublishPdfText(const NgPdfPublishInput &input)
{
#if defined(Q_OS_UNIX)
    return ngPublishPdfTextUnix(input);
#else
    return ngPublishPdfTextPortable(input);
#endif
}
} // namespace

QString ngPdfTextOutputPath(const QString &inputPath)
{
    const QFileInfo input(inputPath);
    const QString dir = input.absolutePath();
    const QString base = input.completeBaseName().isEmpty() ? QStringLiteral("document") : input.completeBaseName();
    const QString inputCanonical = input.canonicalFilePath();
    const QString inputAbsolute = QDir::cleanPath(input.absoluteFilePath());
    auto occupied = [&](const QString &candidate) {
        const QFileInfo info(candidate);
        if (QDir::cleanPath(info.absoluteFilePath()) == inputAbsolute) {
            return true;
        }
        if (info.exists() || info.isSymLink()) {
            return true;
        }
        if (!inputCanonical.isEmpty()) {
            const QString canonical = info.canonicalFilePath();
            if (!canonical.isEmpty() && canonical == inputCanonical) {
                return true;
            }
        }
        return false;
    };
    for (int i = 0; i < 10000; ++i) {
        const QString candidate = dir + QLatin1Char('/') + ngPdfOutputName(base, i);
        if (!occupied(candidate)) {
            return candidate;
        }
    }
    return QString(); // (no free name in the folder; the caller reports the failure)
}

bool NgActivity::startPdfTextExtraction(const QUrl &url, const QString &label, const QString &inputPath, const QString &folder, QObject *context,
                                        const std::function<void(const QString &outputPath, const QString &error)> &done,
                                        const QString &programPath, const QStringList &pdfArguments, const QString &pdfOutputName,
                                        bool pdfArgumentsExplicit)
{
    if (!context || inputPath.isEmpty()) {
        return false;
    }
    auto task = std::make_shared<NgPdfTaskState>();
    task->url = url;
    task->label = label;
    task->inputPath = inputPath;
    task->folder = folder;
    task->programPath = programPath;
    task->pdfArguments = pdfArguments;
    task->pdfOutputName = pdfOutputName;
    task->pdfArgumentsExplicit = pdfArgumentsExplicit;
    task->requestId = ++m_requestSeq;
    task->startedAt = QDateTime::currentMSecsSinceEpoch();
    task->sourceIdentity = captureSourceIdentity(inputPath, folder);
    task->context = context;
    task->done = done;
    auto cleanupTemp = [](const std::shared_ptr<NgPdfTaskState> &t) {
        if (t->tempDir) {
            t->tempDir->remove();
            t->tempDir.reset();
        }
        if (!t->tempPath.isEmpty()) {
            QFile::remove(t->tempPath);
            t->tempPath.clear();
        }
    };
    auto finish = [this, cleanupTemp](const std::shared_ptr<NgPdfTaskState> &t, const QString &outputPath, const QString &error, bool stopped, bool failedStart = false) {
        if (!t || t->finished) {
            return;
        }
        if (t->publishing) {
            // publication is still running in its worker: never release the job/entry before its acknowledgement
            return;
        }
        t->finished = true;
        const QString k = key(t->url);
        m_taskCancellers.remove(t->requestId);
        if (m_activePdfTasks.value(k) == t->requestId) {
            m_activePdfTasks.remove(k);
        }
        if (t->contextConnection) {
            QObject::disconnect(t->contextConnection);
            t->contextConnection = {};
        }
        if (QProcess *process = t->process.data()) {
            QObject::disconnect(process, nullptr, this, nullptr);
            if (process->state() != QProcess::NotRunning) {
                process->kill();
                process->waitForFinished(1000);
            }
            process->deleteLater();
            t->process.clear();
        }
        if (m_taskPids.remove(k)) {
            saveProcesses();
        }
        cleanupTemp(t);
        const QString taskId = QStringLiteral("pdf-%1-%2").arg(QCoreApplication::applicationPid()).arg(t->requestId);
        if (failedStart || (!m_entries.contains(k) && !stopped && !error.isEmpty())) {
            // the queued entry was taken off before launch (or never made) and the job could not start: history says so
            m_stopped.remove(k);
            Done failed;
            failed.url = t->url;
            failed.label = t->label + ngTr(" (could not start)", " (non avviata)");
            failed.startedAt = t->startedAt ? t->startedAt : QDateTime::currentMSecsSinceEpoch();
            failed.endedAt = QDateTime::currentMSecsSinceEpoch();
            failed.stopped = true;
            addToHistory(QStringLiteral("no-%1-%2").arg(QCoreApplication::applicationPid()).arg(t->requestId), failed);
            Q_EMIT changed();
        } else if (m_entries.contains(k)) {
            if (stopped) {
                m_stopped.insert(k);
            }
            remember(k, 0, taskId, outputPath);
        } else if (stopped) {
            m_stopped.remove(k);
        }
        if (t->cancelToken) {
            const quint64 token = t->cancelToken;
            t->cancelToken = 0;
            m_pdfCancelTokens.remove(token);
            clearCanceller(t->url, token);
        }
        m_programs.remove(k);
        m_labels.remove(k);
        t->publishCancel.reset();
        parentDone(k);
        clearIfIdle(t->url);
        const auto callback = t->done;
        t->done = {};
        Q_EMIT changed();
        // deferred: cancellation cleanup in cancel() must finish before a replacement action is launched
        QTimer::singleShot(0, this, &NgActivity::startWaiting);
        if (t->context && !t->context.isNull() && callback) {
            callback(outputPath, error);
        }
    };
    auto handlePublished = [this, finish](const std::shared_ptr<NgPdfTaskState> &task, const NgPdfPublishResult &result) {
        if (!task) {
            return;
        }
        task->publishing = false;
        if (task->finished) {
            // a late result is rolled back only through the ownership handle it returned (never by absolute path)
            if (result.owner) {
                result.owner->rollback();
            }
            if (task->tempDir) {
                task->tempDir->remove();
                task->tempDir.reset();
            }
            if (!task->tempPath.isEmpty()) {
                QFile::remove(task->tempPath);
                task->tempPath.clear();
            }
            return;
        }
        if (task->stopRequested) {
            // Stop/timeout while publishing: the publisher has now acknowledged; remove only our own published file
            if (result.owner) {
                result.owner->rollback();
            }
            finish(task, QString(), task->stopError, task->stopAsUser);
            return;
        }
        switch (result.failure) {
        case NgPdfPublishFailure::None:
            finish(task, result.path, QString(), false);
            break;
        case NgPdfPublishFailure::Cancelled:
            if (result.owner) {
                result.owner->rollback();
            }
            finish(task, QString(), QString(), true);
            break;
        case NgPdfPublishFailure::SourceChanged:
            finish(task, QString(), ngTr("The PDF moved or was replaced while its text was being extracted.", "Il PDF è stato spostato o sostituito durante l'estrazione del testo."), false);
            break;
        case NgPdfPublishFailure::SaveFailed:
            finish(task, QString(), ngTr("The extracted text could not be saved.", "Impossibile salvare il testo estratto."), false);
            break;
        }
    };
    auto launch = [this, finish, handlePublished](const std::shared_ptr<NgPdfTaskState> &t) -> bool {
        if (!t || t->finished) {
            return true;
        }
        if (!t->context || t->context.isNull()) {
            // the operation's context was destroyed while queued: never launch or publish
            finish(t, QString(), QString(), true);
            return true;
        }
        const QString program = ngResolvePdfTextProgram(t->programPath, t->folder);
        const QString programName = t->programPath.isEmpty() ? QStringLiteral("pdftotext") : QFileInfo(t->programPath).fileName();
        const QString startError = ngTr("The text could not be extracted: %1 could not be started.",
                                        "Impossibile estrarre il testo: %1 non è stato avviato.").arg(programName);
        if (program.isEmpty()) {
            finish(t, QString(), startError, false, true);
            return true;
        }
        auto tempDir = std::make_shared<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/dolphin-ng-pdftotext-XXXXXX"));
        if (!tempDir->isValid()) {
            tempDir.reset();
            finish(t,
                   QString(),
                   ngTr("The extracted text could not be saved: the temporary folder is not writable.",
                        "Impossibile salvare il testo estratto: la cartella temporanea non è scrivibile."),
                   false,
                   true);
            return true;
        }
        t->tempDir = tempDir;
        t->tempPath = tempDir->filePath(QStringLiteral("staged.txt"));
        const QString k = key(t->url);
        auto *process = new QProcess(this);
        t->process = process;
        process->setProgram(program);
        QStringList arguments;
        if (t->pdfArgumentsExplicit) {
            arguments = t->pdfArguments;
        } else {
            arguments.append(QStringLiteral("-layout"));
        }
        arguments.append(t->inputPath);
        arguments.append(t->tempPath);
        process->setArguments(arguments);
        process->setWorkingDirectory(t->folder);
        auto stopTask = [this, t, finish] {
            if (t->finished) {
                return;
            }
            const QString taskKey = key(t->url);
            m_stopped.insert(taskKey);
            if (t->publishing) {
                // the publisher owns the output until it acknowledges cancellation; keep the job and its entry
                if (!t->stopRequested) {
                    t->stopRequested = true;
                    t->stopAsUser = true;
                    t->stopError.clear();
                }
                if (t->publishCancel) {
                    t->publishCancel->store(true);
                }
                markStopping(taskKey, t->cancelToken);
                return;
            }
            finish(t, QString(), QString(), true);
        };
        t->cancelToken = setCanceller(t->url, stopTask);
        m_taskCancellers.insert(t->requestId, stopTask);
        m_pdfCancelTokens.insert(t->cancelToken, t->requestId);
        m_programs.insert(k, QStringLiteral("pdftotext"));
        m_labels.insert(k, t->label);
        m_activePdfTasks.insert(k, t->requestId);
        removeOwnerView(t->url, 0); // the queued entry view gives way to this task's own view
        set(t->url, -1, t->label + QChar(0x2026), t->cancelToken);
        QObject::connect(process, &QProcess::started, this, [this, t] {
            if (t->finished || !t->process) {
                return;
            }
            const qint64 pid = t->process->processId();
            if (pid > 0) {
                m_taskPids.insert(key(t->url), pid);
                saveProcesses();
            }
        });
        QObject::connect(process, &QProcess::errorOccurred, this, [t, finish, startError](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart && !t->finished) {
                finish(t, QString(), startError, false, true);
            }
        });
        QObject::connect(process,
                         QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         this,
                         [this, t, finish, handlePublished](int exitCode, QProcess::ExitStatus status) {
                             if (t->finished) {
                                 return;
                             }
                             if (status != QProcess::NormalExit || exitCode != 0) {
                                 finish(t, QString(), ngTr("The text could not be extracted from the PDF.", "Impossibile estrarre il testo dal PDF."), false);
                                 return;
                             }
                             // publication runs off the GUI thread and is anchored to the verified source directory;
                             // no other file appearing in the folder is attributed to this extraction
                             t->publishing = true;
                             t->publishCancel = std::make_shared<std::atomic<bool>>(false);
                             if (t->stopRequested) {
                                 t->publishCancel->store(true);
                             }
                             NgPdfPublishInput input;
                             input.inputPath = t->inputPath;
                             input.folder = t->folder;
                             input.tempPath = t->tempPath;
                             input.outputName = t->pdfOutputName;
                             input.identity = t->sourceIdentity;
                             input.cancel = t->publishCancel;
                             const std::shared_ptr<NgPdfTaskState> task = t;
                             (void)QtConcurrent::run([this, input, task, handlePublished] {
                                 const NgPdfPublishResult result = ngPublishPdfText(input);
                                 QMetaObject::invokeMethod(this, [task, result, handlePublished] {
                                     handlePublished(task, result);
                                 }, Qt::QueuedConnection);
                             });
                         });
        bool ok = false;
        int timeout = qEnvironmentVariableIntValue("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS", &ok);
        if (!ok || timeout <= 0) {
            timeout = 120 * 1000;
        }
        const QString timeoutError = ngTr("The text could not be extracted: pdftotext took too long.",
                                          "Impossibile estrarre il testo: pdftotext ha impiegato troppo tempo.");
        QTimer::singleShot(timeout, process, [this, t, finish, timeoutError] {
            if (t->finished) {
                return;
            }
            const QString taskKey = key(t->url);
            if (t->publishing) {
                if (!t->stopRequested) {
                    t->stopRequested = true;
                    t->stopAsUser = false;
                    t->stopError = timeoutError;
                }
                if (t->publishCancel) {
                    t->publishCancel->store(true);
                }
                markStopping(taskKey, t->cancelToken);
                return;
            }
            if (t->process && t->process->state() != QProcess::NotRunning) {
                finish(t, QString(), timeoutError, false);
            }
        });
        process->start();
        return true;
    };
    std::weak_ptr<NgPdfTaskState> weakTask = task;
    task->contextConnection = QObject::connect(context, &QObject::destroyed, this, [this, weakTask] {
        if (auto locked = weakTask.lock(); locked && !locked->finished) {
            locked->context = nullptr; // do not call back into an object being destroyed
            cancelPdfRequest(locked->requestId);
        }
    });
    Waiting job;
    job.url = url;
    job.label = label;
    job.program = QStringLiteral("pdftotext");
    job.folder = folder;
    job.requestId = task->requestId;
    job.customLaunch = [launch, task]() {
        return launch(task);
    };
    const QString k = key(url);
    const bool fileBusy = m_pids.contains(k) || m_cancellers.contains(k) || m_remotePdfOwners.contains(k);
    if (fileBusy || (ngSetting("JOBS_SERIES") == QLatin1String("1") && !m_programs.isEmpty())) {
        m_queue.append(job);
        if (!fileBusy) {
            set(url, -1, ngTr("Queued", "In coda"));
        }
        return true;
    }
    return launch(task);
}

bool ngStartPdfTextExtraction(const QString &inputPath, QObject *context, std::function<void(const QString &outputPath, const QString &error)> done,
                              QString *startupError, const QString &programPath, const QStringList &pdfArguments,
                              const QString &pdfOutputName, bool pdfArgumentsExplicit)
{
    auto fail = [startupError](const QString &message) {
        if (startupError) {
            *startupError = message;
        }
        return false;
    };
    if (startupError) {
        startupError->clear();
    }
    if (!context || inputPath.isEmpty()) {
        return fail(ngTr("The PDF cannot be extracted: the file is not available.", "Impossibile estrarre il testo: il file non è disponibile."));
    }
    const QFileInfo input(inputPath);
    if (!input.isFile() || !input.isReadable()) {
        return fail(ngTr("The PDF cannot be extracted: the file is not readable or no longer exists.",
                         "Impossibile estrarre il testo: il file non è leggibile o non esiste più."));
    }
    const QString program = ngResolvePdfTextProgram(programPath, input.absolutePath());
    if (program.isEmpty()) {
        const QString programName = programPath.isEmpty() ? QStringLiteral("pdftotext") : QFileInfo(programPath).fileName();
        return fail(ngTr("This needs the program “%1”, which is not installed.", "Serve il programma «%1», che non è installato.").arg(programName));
    }
    const QUrl url = QUrl::fromLocalFile(input.absoluteFilePath());
    return NgActivity::self()->startPdfTextExtraction(url,
                                                      ngTr("Extract the text", "Estrai il testo"),
                                                      input.absoluteFilePath(),
                                                      input.absolutePath(),
                                                      context,
                                                      done,
                                                      program,
                                                      pdfArguments,
                                                      pdfOutputName,
                                                      pdfArgumentsExplicit);
}

quint64 NgActivity::setCanceller(const QUrl &url, const std::function<void()> &cancel)
{
    const quint64 token = ++m_cancellerSeq;
    m_cancellers[key(url)].append({token, cancel});
    return token;
}

void NgActivity::clearCanceller(const QUrl &url, quint64 token)
{
    const QString k = key(url);
    auto it = m_cancellers.find(k);
    if (it != m_cancellers.end()) {
        auto &list = it.value();
        for (int i = 0; i < list.size(); ++i) {
            if (list.at(i).first == token) {
                list.removeAt(i);
                break;
            }
        }
        if (list.isEmpty()) {
            m_cancellers.erase(it);
        }
    }
    removeOwnerView(url, token);
    // cleanup of this canceller is done: wake work queued behind it (deferred so the caller finishes first)
    QTimer::singleShot(0, this, &NgActivity::startWaiting);
}

void NgActivity::clearIfIdle(const QUrl &url)
{
    const QString k = key(url);
    if (m_pids.contains(k) || m_cancellers.contains(k) || m_remotePdfOwners.contains(k) || m_activePdfTasks.contains(k)
        || m_taskPids.contains(k)) {
        return;
    }
    for (const Waiting &job : std::as_const(m_queue)) {
        if (key(job.url) == k) {
            return;
        }
    }
    if (m_entries.contains(k)) {
        dropEntry(k);
        parentDone(k);
        Q_EMIT changed();
    }
}

void NgActivity::cancelPdfRequest(quint64 requestId)
{
    if (auto it = m_taskCancellers.find(requestId); it != m_taskCancellers.end()) {
        const auto cancelTask = it.value();
        cancelTask(); // finish() removes the entry (or, while publishing, keeps it until the publisher acknowledges)
        return;
    }
    // queued PDF request owned by the destroyed context: remove only that request, leave an active task on the URL
    for (int i = 0; i < m_queue.size(); ++i) {
        if (m_queue.at(i).requestId == requestId) {
            const QUrl url = m_queue.at(i).url;
            m_queue.removeAt(i);
            clearIfIdle(url);
            Q_EMIT changed();
            return;
        }
    }
}

void NgActivity::cancel(const QUrl &url, bool queued, quint64 jobId)
{
    const QString k = key(url);
    // a Jobs row names the exact request it controls: take off only that queued request
    if (queued && jobId) {
        for (int i = 0; i < m_queue.size(); ++i) {
            if (m_queue.at(i).requestId == jobId && key(m_queue.at(i).url) == k) {
                m_queue.removeAt(i);
                clearIfIdle(url);
                Q_EMIT changed();
                QTimer::singleShot(0, this, &NgActivity::startWaiting);
                return;
            }
        }
        return;
    }
    // a running Jobs row names the exact task it controls (PDF request or detached quick action)
    if (!queued && jobId) {
        if (m_activePdfTasks.value(k) == jobId) {
            cancelPdfRequest(jobId);
            return;
        }
        if (m_activeProcessIds.value(k) == jobId && m_pids.contains(k)) {
            m_stopped.insert(k);
            const pid_t pid = static_cast<pid_t>(m_pids.value(k));
            ::kill(-pid, SIGTERM);
            ::kill(pid, SIGTERM);
            m_watched.remove(k);
            for (auto it = m_links.begin(); it != m_links.end();) {
                if (key(it->second) == k) {
                    dropEntry(it.key());
                    m_pids.remove(it.key());
                    it = m_links.erase(it);
                    Q_EMIT linksChanged();
                } else {
                    ++it;
                }
            }
            if (m_entries.contains(k)) {
                m_entries[k].text = ngTr("Stopping…", "Annullamento…");
                m_entries[k].percent = -1;
            }
            Q_EMIT changed();
            QTimer::singleShot(0, this, &NgActivity::startWaiting);
            return;
        }
        return;
    }
    if (!queued) {
        // the file row's stop control stops the work whose label/progress it shows: the visible operation owns
        // the row until it ends, so an overlapping KIO job and a PDF extraction never steal each other's Stop
        const bool hasOwner = m_entryOwners.contains(k);
        const quint64 owner = hasOwner ? m_entryOwners.value(k) : 0;
        if (owner == RemotePdfOwnerToken
            || (!hasOwner && m_remotePdfOwners.contains(k) && !m_activePdfTasks.contains(k) && !m_cancellers.contains(k)
                && !m_pids.contains(k))) {
            if (requestRemotePdfCancel(url)) {
                markStopping(k, RemotePdfOwnerToken);
                Q_EMIT changed();
            }
            return;
        }
        if (owner != 0 && owner != RemotePdfOwnerToken) {
            if (const auto request = m_pdfCancelTokens.constFind(owner); request != m_pdfCancelTokens.cend()) {
                cancelPdfRequest(request.value());
                return;
            }
            auto cancellerIt = m_cancellers.find(k);
            if (cancellerIt != m_cancellers.end()) {
                std::function<void()> cancelThis;
                auto &list = cancellerIt.value();
                for (int i = 0; i < list.size(); ++i) {
                    if (list.at(i).first == owner) {
                        cancelThis = list.at(i).second;
                        list.removeAt(i);
                        break;
                    }
                }
                if (list.isEmpty()) {
                    m_cancellers.erase(cancellerIt);
                }
                if (cancelThis) {
                    removeOwnerView(url, owner);
                    cancelThis(); // stop only this operation; another canceller (e.g. PDF) on the URL stays
                    if (m_entries.contains(k) && !m_entryOwners.contains(k)) {
                        m_entries[k].text = ngTr("Stopping…", "Annullamento…");
                        m_entries[k].percent = -1;
                    }
                    Q_EMIT changed();
                    return;
                }
            }
            // stale view token (the operation already removed itself): fall through to the active work
        }
        if (m_remotePdfOwners.contains(k) && !m_activePdfTasks.contains(k) && !m_cancellers.contains(k) && !m_pids.contains(k)) {
            if (requestRemotePdfCancel(url)) {
                markStopping(k, RemotePdfOwnerToken);
                Q_EMIT changed();
            }
            return;
        }
        if (m_activePdfTasks.contains(k)) {
            cancelPdfRequest(m_activePdfTasks.value(k));
            return;
        }
    }
    // the work going on, when there is one; else (or when asked for) the one waiting, taken off the queue. The
    // file's entry is the queued one only while nothing is at work on it
    const bool atWork = m_pids.contains(k) || m_cancellers.contains(k);
    for (int i = 0; (queued || !atWork) && i < m_queue.count(); ++i) {
        if (key(m_queue.at(i).url) == k) {
            m_queue.removeAt(i);
            if (!atWork) {
                clearIfIdle(url);
            }
            Q_EMIT changed();
            if (!atWork) {
                QTimer::singleShot(0, this, &NgActivity::startWaiting);
            }
            return;
        }
    }
    if (queued) {
        return;
    }
    if (m_pids.contains(k)) {
        // a detached quick action: stop that process alone; KIO cancellers registered on the same URL stay untouched
        m_stopped.insert(k);
        const pid_t pid = static_cast<pid_t>(m_pids.value(k));
        ::kill(-pid, SIGTERM);
        ::kill(pid, SIGTERM);
    } else if (m_cancellers.contains(k)) {
        const auto cancellers = m_cancellers.take(k);
        for (const auto &canceller : cancellers) {
            removeOwnerView(url, canceller.first);
        }
        for (const auto &canceller : cancellers) {
            canceller.second();
        }
    } else {
        return;
    }
    // what it was making is not coming: untie it now
    bool untied = false;
    for (auto it = m_links.begin(); it != m_links.end();) {
        if (key(it->second) == k) {
            dropEntry(it.key());
            m_pids.remove(it.key());
            it = m_links.erase(it);
            untied = true;
        } else {
            ++it;
        }
    }
    m_watched.remove(k);
    if (m_entries.contains(k)) {
        m_entries[k].text = ngTr("Stopping…", "Annullamento…");
        m_entries[k].percent = -1;
    }
    if (untied) {
        Q_EMIT linksChanged();
    }
    Q_EMIT changed();
    // dispatch replacement work only after this cancellation cleanup has returned
    QTimer::singleShot(0, this, &NgActivity::startWaiting);
}

qreal NgActivity::growth(const QUrl &url) const
{
    if (m_linkedAt.isEmpty()) {
        return 1;
    }
    const QString k = key(url);
    qint64 at = m_linkedAt.value(k, 0);
    if (!at) {
        for (auto it = m_links.cbegin(); it != m_links.cend(); ++it) {
            if (key(it->second) == k) {
                at = qMax(at, m_linkedAt.value(it.key(), 0));
            }
        }
    }
    return at ? qBound<qreal>(0, (QDateTime::currentMSecsSinceEpoch() - at) / 420.0, 1) : 1;
}

bool NgActivity::growing() const
{
    // (also while a bubble fades out: the same repaints)
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    return !m_fadingSince.isEmpty() || std::any_of(m_linkedAt.cbegin(), m_linkedAt.cend(), [now](qint64 at) {
        return now - at < 600;
    });
}

qreal NgActivity::phase() const
{
    return m_phase;
}

void NgActivity::processEnded(const QString &k, qint64 pid)
{
    // all that ends with a process, but its line in m_pids (left to the caller, who may be walking that list)
    if (!m_links.contains(k)) {
        remember(k, pid); // (a result waiting with its source's process is no work of its own)
    }
    m_activeProcessIds.remove(k);
    m_programs.remove(k);
    m_labels.remove(k);
    dropEntry(k);
    m_cancellers.remove(k);
    if (m_progressFiles.contains(k)) {
        QFile::remove(m_progressFiles.take(k));
    }
    parentDone(k);
}

void NgActivity::tick()
{
    // processes started for quick actions: done when they are gone (they are detached: no zombie stays behind)
    static int slow = 0;
    bool saveLater = false;
    bool remoteEnded = false;
    if (++slow >= 8) {
        slow = 0;
        processPdfCancelRequests();
        for (auto it = m_remotePdfOwners.begin(); it != m_remotePdfOwners.end();) {
            bool alive = ::kill(static_cast<pid_t>(it.value()), 0) == 0;
#if defined(Q_OS_UNIX)
            const QString start = m_remotePdfOwnerStarts.value(it.key());
            if (alive && !start.isEmpty() && ngProcessStartStamp(it.value()) != start) {
                alive = false;
            }
#endif
            if (alive) {
                ++it;
                continue;
            }
            const QString k = it.key();
            const QUrl url = m_remotePdfUrls.take(k);
            m_remotePdfWorkerPids.remove(k);
            m_remotePdfRequestIds.remove(k);
            m_remotePdfNonces.remove(k);
            m_remotePdfOwnerStarts.remove(k);
            m_programs.remove(k);
            m_labels.remove(k);
            m_stopped.remove(k);
            it = m_remotePdfOwners.erase(it);
            removeOwnerView(url, RemotePdfOwnerToken);
            clearIfIdle(url);
            remoteEnded = true;
            Q_EMIT changed();
        }
        if (remoteEnded) {
            QTimer::singleShot(0, this, &NgActivity::startWaiting);
        }
        for (auto it = m_pids.begin(); it != m_pids.end();) {
            if (::kill(static_cast<pid_t>(it.value()), 0) != 0) {
                processEnded(it.key(), it.value());
                saveLater = true;
                it = m_pids.erase(it);
            } else {
                // how far it is, if the program says so
                const QString progressFile = m_progressFiles.value(it.key());
                QFile file(progressFile);
                if (!progressFile.isEmpty() && file.open(QIODevice::ReadOnly)) {
                    bool ok = false;
                    const int percent = QString::fromLatin1(file.read(16)).trimmed().toInt(&ok);
                    auto entry = m_entries.find(it.key());
                    if (ok && percent >= 0 && percent <= 100 && entry != m_entries.end() && entry->percent != percent) {
                        entry->percent = percent;
                        Q_EMIT changed();
                    }
                }
                ++it;
            }
        }
    }
    if (saveLater) {
        saveProcesses();
        startWaiting();
    }
    const bool grows = growing();
    if (grows) {
        Q_EMIT changed();
    }
    if (m_entries.isEmpty()) {
        if (!grows) {
            m_timer.stop();
            Q_EMIT changed(); // one last repaint, to take the marks away
        }
        return;
    }
    bool turning = false;
    for (const Entry &e : std::as_const(m_entries)) {
        turning = turning || e.percent < 0;
    }
    if (turning) {
        m_phase = std::fmod(m_phase + 0.03, 1.0);
        Q_EMIT changed();
    }
}

static int s_ngActionsGeneration = 0; // dolphin-ng: grows when the quick actions editor applied

QString ngQuickActionIdentity(const NgQuickAction &action)
{
    QString identity = action.id + QChar(0x1f) + action.program + QChar(0x1f) + action.arguments.join(QChar(0x1f));
    if (action.program == QLatin1String("@pdf-text")) {
        identity += QChar(0x1f) + action.pdfProgram;
        identity += QChar(0x1f) + (action.pdfArgumentsExplicit ? QStringLiteral("1") : QStringLiteral("0"));
        identity += QChar(0x1f) + action.pdfArguments.join(QChar(0x1f));
        identity += QChar(0x1f) + action.pdfOutputName;
        identity += QChar(0x1f) + action.pdfError;
    }
    for (const auto &choice : action.choices) {
        identity += QChar(0x1e) + choice.first + QChar(0x1f) + choice.second.join(QChar(0x1f));
    }
    return identity;
}

QList<NgQuickAction> ngQuickActionsFor(const QString &localPath, const QString &mime, const QString &appMime)
{
    static QHash<QString, QList<NgQuickAction>> cache;
    static int generation = 0;
    if (generation != s_ngActionsGeneration) {
        generation = s_ngActionsGeneration;
        cache.clear();
    }
    const QString applicationsMime = appMime.isEmpty() ? mime : appMime;
    const QString key = localPath + QLatin1Char('|') + mime + QLatin1Char('|') + applicationsMime;
    auto it = cache.constFind(key);
    if (it == cache.constEnd()) {
        if (cache.size() > 4000) {
            cache.clear();
        }
        it = cache.insert(key, ngQuickActionsCompute(localPath, mime, applicationsMime));
    }
    return *it;
}

// ng-transcribe (ng/ng-transcribe), installed as a command: in PATH or in ~/.local/bin, which a session started
// from a menu may not have in PATH
static QString ngTranscriber()
{
    static const QString path = [] {
        QString p = QStandardPaths::findExecutable(QStringLiteral("ng-transcribe"));
        const QString local = QDir::homePath() + QStringLiteral("/.local/bin/ng-transcribe");
        if (p.isEmpty() && QFileInfo(local).isExecutable()) {
            p = local;
        }
        return p;
    }();
    return path;
}

// dolphin-ng: pin to the top / unpin, the last button of the quick actions (drawn by ngDrawPin)
static NgQuickAction ngPinAction()
{
    NgQuickAction pin;
    pin.id = QStringLiteral("pin");
    pin.label = ngTr("Pin to the top / Unpin", "Fissa in alto / Togli dall'alto");
    pin.program = QStringLiteral("@pin");
    pin.icon = QStringLiteral("ng-pin");
    return pin;
}

void ngDrawPin(QPainter *painter, const QRectF &box, const QColor &ink, bool filled, qreal stroke)
{
    // drawn upright on the 24 grid, then tilted like a pin pushed into a board
    QPainterPath body;
    body.moveTo(10, 4);
    body.lineTo(10, 8.6);
    body.lineTo(7.2, 11.8);
    body.quadTo(6.8, 12.3, 7.2, 12.9);
    body.lineTo(7.6, 13.4);
    body.lineTo(16.4, 13.4);
    body.lineTo(16.8, 12.9);
    body.quadTo(17.2, 12.3, 16.8, 11.8);
    body.lineTo(14, 8.6);
    body.lineTo(14, 4);
    body.closeSubpath();
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->translate(box.center());
    const qreal k = qMin(box.width(), box.height()) / 24.0;
    painter->scale(k, k);
    painter->rotate(40);
    painter->translate(-12, -12);
    QPen pen(ink, stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter->setPen(pen);
    painter->setBrush(filled ? QBrush(ink) : Qt::NoBrush);
    painter->drawPath(body);
    painter->drawLine(QPointF(8.6, 4), QPointF(15.4, 4)); // the head
    painter->drawLine(QPointF(12, 13.4), QPointF(12, 20.5)); // the needle
    painter->restore();
}

static const QSet<QString> &ngArchiveMimes()
{
    static const QSet<QString> archives{QStringLiteral("application/zip"),
                                        QStringLiteral("application/x-tar"),
                                        QStringLiteral("application/x-compressed-tar"),
                                        QStringLiteral("application/x-bzip-compressed-tar"),
                                        QStringLiteral("application/x-xz-compressed-tar"),
                                        QStringLiteral("application/x-zstd-compressed-tar"),
                                        QStringLiteral("application/x-7z-compressed"),
                                        QStringLiteral("application/vnd.rar"),
                                        QStringLiteral("application/x-rar"),
                                        QStringLiteral("application/gzip"),
                                        QStringLiteral("application/x-bzip"),
                                        QStringLiteral("application/x-xz"),
                                        QStringLiteral("application/zstd")};
    return archives;
}

void ngQuickActionsChanged()
{
    ++s_ngActionsGeneration;
}

QStringList ngActionKinds()
{
    return {QStringLiteral("image"), QStringLiteral("pdf"), QStringLiteral("audio"), QStringLiteral("video"), QStringLiteral("archive"), QStringLiteral("all")};
}

QString ngActionKindName(const QString &kind)
{
    if (kind == QLatin1String("image")) {
        return ngTr("Images", "Immagini");
    } else if (kind == QLatin1String("pdf")) {
        return QStringLiteral("PDF");
    } else if (kind == QLatin1String("audio")) {
        return QStringLiteral("Audio");
    } else if (kind == QLatin1String("video")) {
        return QStringLiteral("Video");
    } else if (kind == QLatin1String("archive")) {
        return ngTr("Archives", "Archivi");
    } else if (kind == QLatin1String("all")) {
        return ngTr("Every file", "Tutti i file");
    }
    return kind; // a pattern: "*.md", "text/markdown"
}

QString ngActionKindOf(const QString &mime)
{
    if (mime.startsWith(QLatin1String("image/")) && !mime.contains(QLatin1String("svg"))) {
        return QStringLiteral("image");
    } else if (ngArchiveMimes().contains(mime)) {
        return QStringLiteral("archive");
    } else if (mime == QLatin1String("application/pdf")) {
        return QStringLiteral("pdf");
    } else if (mime.startsWith(QLatin1String("audio/"))) {
        return QStringLiteral("audio");
    } else if (mime.startsWith(QLatin1String("video/"))) {
        return QStringLiteral("video");
    }
    return QString();
}

QList<NgActionInfo> ngBuiltinActions(const QString &kind)
{
    auto info = [&kind](const char *id, const QString &label, const char *icon, const char *command) {
        NgActionInfo a;
        a.id = QString::fromLatin1(id);
        a.label = label;
        a.icon = QString::fromLatin1(icon);
        a.command = QString::fromLatin1(command);
        a.kind = kind;
        return a;
    };
    if (kind == QLatin1String("image")) {
        return {info("resize", ngTr("Resize", "Ridimensiona"), "view-fullscreen", "magick {file} -resize {choice} {name}-{choice}.{ext}"),
                info("gif-mp4", ngTr("To MP4 (GIF)", "In MP4 (GIF)"), "video-x-generic", "ffmpeg -i {file} -movflags faststart -pix_fmt yuv420p {name}.mp4")};
    } else if (kind == QLatin1String("pdf")) {
        // (the pdf-text template is only shown in the editor: copying it into a custom action is wrapped by
        // ngQuickActionFromCustom() into the safe extraction path, never executed as a shell command)
        return {info("pdf-png", ngTr("To PNG", "In PNG"), "image-x-generic", "pdftoppm -png -r 150 {file} {name}"),
                info("pdf-text", ngTr("Extract the text", "Estrai il testo"), "text-plain", "pdftotext -layout {file} {name}.txt")};
    } else if (kind == QLatin1String("audio")) {
        return {info("transcribe", ngTr("Transcribe", "Trascrivi"), "text-x-generic", "ng-transcribe {file}"),
                info("to-mp3", ngTr("To MP3", "In MP3"), "audio-x-generic", "ffmpeg -i {file} -q:a 2 {name}.mp3"),
                info("to-flac", ngTr("To FLAC", "In FLAC"), "audio-x-generic", "ffmpeg -i {file} {name}.flac")};
    } else if (kind == QLatin1String("video")) {
        return {info("to-mp4", ngTr("To MP4", "In MP4"), "video-x-generic", "ffmpeg -i {file} -c:v libx264 -crf 23 -c:a aac {name}.mp4"),
                info("video-mp3", ngTr("Extract the audio (MP3)", "Estrai l'audio (MP3)"), "audio-x-generic", "ffmpeg -i {file} -vn -q:a 2 {name}.mp3"),
                info("separate", ngTr("Separate audio and video", "Separa audio e video"), "split", "ffmpeg -i {file} -an -c copy \"{name} (video).{ext}\"; ffmpeg -i {file} -vn -c copy \"{name} (audio).mka\""),
                info("transcribe", ngTr("Transcribe", "Trascrivi"), "text-x-generic", "ng-transcribe {file}"),
                info("frame", ngTr("Frame to PNG", "Fotogramma in PNG"), "camera-photo", "ffmpeg -ss 1 -i {file} -frames:v 1 {name}-1s.png")};
    } else if (kind == QLatin1String("archive")) {
        return {info("extract", ngTr("Extract here", "Estrai qui"), "folder-download", "ark --batch --autosubfolder {file}")};
    } else if (kind == QLatin1String("all")) {
        return {info("app", ngTr("The other application for the type", "L'altra applicazione per il tipo"), "applications-other", ""),
                info("openwith", ngTr("Open with…", "Apri con…"), "overflow-menu", ""),
                info("cut", ngTr("Cut", "Taglia"), "edit-cut", ""),
                info("copy", ngTr("Copy", "Copia"), "edit-copy", ""),
                info("pin", ngTr("Pin to the top", "Fissa in alto"), "ng-pin", "")};
    }
    return {};
}

QString ngActionsFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/dolphin-ng/actions");
}

QList<NgActionInfo> ngCustomActions()
{
    static int generation = -1;
    static QList<NgActionInfo> cached;
    if (generation == s_ngActionsGeneration) {
        return cached;
    }
    generation = s_ngActionsGeneration;
    cached.clear();
    const QDir folder(ngActionsFolder());
    const QStringList files = folder.entryList({QStringLiteral("*.desktop")}, QDir::Files, QDir::Name);
    for (const QString &file : files) {
        const KConfig config(folder.filePath(file), KConfig::SimpleConfig);
        const KConfigGroup entry = config.group(QStringLiteral("Desktop Entry"));
        NgActionInfo a;
        a.id = QStringLiteral("custom:") + QFileInfo(file).completeBaseName();
        a.label = entry.readEntry("Name");
        a.icon = entry.readEntry("Icon", QStringLiteral("system-run"));
        a.command = entry.readEntry("X-NG-Command");
        a.kind = entry.readEntry("X-NG-Kind");
        a.choices = entry.readEntry("X-NG-Choices", QStringList());
        a.confirm = entry.readEntry("X-NG-Confirm", false);
        a.custom = true;
        if (!a.label.isEmpty() && !a.command.isEmpty() && !a.kind.isEmpty()) {
            cached.append(a);
        }
    }
    return cached;
}

bool ngWriteCustomAction(const NgActionInfo &action)
{
    if (!action.id.startsWith(QLatin1String("custom:"))) {
        return false;
    }
    QDir().mkpath(ngActionsFolder());
    KConfig config(ngActionsFolder() + QLatin1Char('/') + action.id.mid(7) + QStringLiteral(".desktop"), KConfig::SimpleConfig);
    KConfigGroup entry = config.group(QStringLiteral("Desktop Entry"));
    entry.writeEntry("Type", QStringLiteral("Service"));
    entry.writeEntry("Name", action.label);
    entry.writeEntry("Icon", action.icon);
    entry.writeEntry("X-NG-Kind", action.kind);
    entry.writeEntry("X-NG-Command", action.command);
    if (action.choices.isEmpty()) {
        entry.deleteEntry("X-NG-Choices");
    } else {
        entry.writeEntry("X-NG-Choices", action.choices);
    }
    entry.writeEntry("X-NG-Confirm", action.confirm);
    return config.sync();
}

namespace
{
// does a pattern ("*.md;*.markdown", "text/markdown") take this file?
bool ngPatternTakes(const QString &pattern, const QString &fileName, const QString &mime)
{
    const QStringList parts = pattern.split(QRegularExpression(QStringLiteral("[;,]\\s*")), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        const QString p = part.trimmed();
        if (p.contains(QLatin1Char('/'))) {
            if (p == mime || (p.endsWith(QLatin1String("/*")) && mime.startsWith(p.left(p.length() - 1)))) {
                return true;
            }
            static QMimeDatabase db;
            if (db.mimeTypeForName(mime).inherits(p)) {
                return true;
            }
        } else if (QRegularExpression(QRegularExpression::wildcardToRegularExpression(p), QRegularExpression::CaseInsensitiveOption).match(fileName).hasMatch()) {
            return true;
        }
    }
    return false;
}

// expands the executable token of a custom pdftotext command as sh would for its quoting: ~ and $HOME are
// expanded unquoted, $HOME/${HOME} in double quotes, and nothing inside single quotes
QString ngExpandPdfProgramToken(const QString &token)
{
    const bool singleQuoted = token.startsWith(QLatin1Char('\''));
    const bool doubleQuoted = token.startsWith(QLatin1Char('"'));
    QString program = token;
    if (program.size() >= 2
        && ((program.startsWith(QLatin1Char('"')) && program.endsWith(QLatin1Char('"')))
            || (program.startsWith(QLatin1Char('\'')) && program.endsWith(QLatin1Char('\''))))) {
        program = program.mid(1, program.size() - 2);
    }
    if (singleQuoted) {
        return program;
    }
    QString envHome = qEnvironmentVariable("HOME");
    if (envHome.isEmpty()) {
        envHome = QDir::homePath();
    }
    if (program.startsWith(QLatin1String("${HOME}/"))) {
        program = envHome + program.mid(7);
    } else if (program.startsWith(QLatin1String("$HOME/"))) {
        program = envHome + program.mid(5);
    } else if (!doubleQuoted && program.startsWith(QLatin1String("~/"))) {
        program = envHome + program.mid(1);
    }
    return program;
}

// parses the rest of a custom pdftotext command into supported options and a requested output name
bool ngParsePdfCommandTail(const QString &tail, const QFileInfo &file, QStringList &options, QString &outputName)
{
    QStringList words;
    QString word;
    bool inWord = false;
    QChar quote;
    for (int i = 0; i < tail.length(); ++i) {
        const QChar c = tail.at(i);
        if (!quote.isNull()) {
            if (c == quote) {
                quote = QChar();
                inWord = true;
                continue;
            }
            if (quote == QLatin1Char('"')) {
                if (c == QLatin1Char('\\') && i + 1 < tail.length()) {
                    word += tail.at(++i);
                    continue;
                }
                if (c == QLatin1Char('$') || c == QLatin1Char('`')) {
                    return false;
                }
            }
            word += c;
            continue;
        }
        if (c.isSpace()) {
            if (inWord) {
                words.append(word);
                word.clear();
                inWord = false;
            }
            continue;
        }
        if (c == QLatin1Char('\\')) {
            if (i + 1 >= tail.length()) {
                return false;
            }
            word += tail.at(++i);
            inWord = true;
            continue;
        }
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            quote = c;
            inWord = true;
            continue;
        }
        if (QStringLiteral(";|&<>()$`").contains(c)) {
            return false;
        }
        if (c == QLatin1Char('{') || c == QLatin1Char('}')) {
            static const QStringList placeholders{QStringLiteral("{file}"), QStringLiteral("{name}"),
                                                  QStringLiteral("{ext}"), QStringLiteral("{dir}"), QStringLiteral("{choice}")};
            bool matched = false;
            for (const QString &placeholder : placeholders) {
                if (QStringView(tail).mid(i).startsWith(placeholder)) {
                    word += placeholder;
                    i += placeholder.length() - 1;
                    inWord = true;
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                return false;
            }
            continue;
        }
        word += c;
        inWord = true;
    }
    if (!quote.isNull()) {
        return false;
    }
    if (inWord) {
        words.append(word);
    }
    int inputIndex = -1;
    for (int i = 0; i < words.size(); ++i) {
        if (words.at(i) == QLatin1String("{file}")) {
            if (inputIndex >= 0) {
                return false;
            }
            inputIndex = i;
        }
    }
    if (inputIndex < 0) {
        return false;
    }
    static const QSet<QString> flags{QStringLiteral("-layout"), QStringLiteral("-raw"), QStringLiteral("-nodiag"),
                                     QStringLiteral("-htmlmeta"), QStringLiteral("-tsv"), QStringLiteral("-nopgbrk"),
                                     QStringLiteral("-q")};
    static const QSet<QString> valued{QStringLiteral("-f"), QStringLiteral("-l"), QStringLiteral("-r"), QStringLiteral("-x"),
                                      QStringLiteral("-y"), QStringLiteral("-W"), QStringLiteral("-H"), QStringLiteral("-fixed"),
                                      QStringLiteral("-remove-hyphens"), QStringLiteral("-enc"), QStringLiteral("-opw"),
                                      QStringLiteral("-upw"), QStringLiteral("-eol")};
    options.clear();
    for (int i = 0; i < inputIndex; ++i) {
        const QString &wordAt = words.at(i);
        if (wordAt.contains(QLatin1Char('{')) || wordAt.contains(QLatin1Char('}'))) {
            return false;
        }
        if (flags.contains(wordAt)) {
            options.append(wordAt);
            continue;
        }
        if (valued.contains(wordAt)) {
            if (i + 1 >= inputIndex) {
                return false;
            }
            const QString &value = words.at(++i);
            if (value.contains(QLatin1Char('{')) || value.contains(QLatin1Char('}'))) {
                return false;
            }
            options.append(wordAt);
            options.append(value);
            continue;
        }
        return false;
    }
    outputName.clear();
    if (inputIndex + 1 == words.size()) {
        return true; // no output argument: use the default output name
    }
    if (inputIndex + 2 != words.size()) {
        return false;
    }
    QString out = words.at(inputIndex + 1);
    if (out.isEmpty() || out == QLatin1String("-") || out.contains(QLatin1String("{file}"))
        || out.contains(QLatin1String("{choice}"))) {
        return false;
    }
    const QString base = file.completeBaseName().isEmpty() ? QStringLiteral("document") : file.completeBaseName();
    out.replace(QLatin1String("{name}"), base);
    out.replace(QLatin1String("{ext}"), file.suffix());
    out.replace(QLatin1String("{dir}"), file.absolutePath());
    if (out.contains(QLatin1Char('{')) || out.contains(QLatin1Char('}'))) {
        return false;
    }
    const QString folder = QDir(file.absolutePath()).absolutePath();
    const QString cleaned = QDir::cleanPath(QDir::isAbsolutePath(out) ? out : folder + QLatin1Char('/') + out);
    const QString folderPrefix = folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/');
    if (!cleaned.startsWith(folderPrefix)) {
        return false;
    }
    const QString name = cleaned.mid(folderPrefix.size());
    if (name.contains(QLatin1Char('/')) || !ngValidPdfOutputName(name)) {
        return false;
    }
    outputName = name;
    return true;
}

// a user's action for one file: run with sh, the placeholders as positional parameters (so a name with spaces
// or quotes is passed as it is, inside quotes or not)
NgQuickAction ngQuickActionFromCustom(const NgActionInfo &info, const QString &localPath)
{
    const QFileInfo file(localPath);
    // dolphin-ng: a copied/custom PDF text action cannot bypass safe extraction (B2). The copied built-in template
    // (or any custom command whose program is pdftotext) is routed through the same safe staging/publish worker;
    // arbitrary shell actions remain the user's own (out of scope of the PDF safety guarantee).
    static const QRegularExpression pdftotextCommand(QStringLiteral("^\\s*(\"(?:[^\"]*/)?pdftotext(?:\\.exe)?\"|'(?:[^']*/)?pdftotext(?:\\.exe)?'|(?:[^\\s\"']*/)?pdftotext(?:\\.exe)?)(?:\\s|$)"));
    const QRegularExpressionMatch match = pdftotextCommand.match(info.command);
    if (match.hasMatch()) {
        const QString program = ngExpandPdfProgramToken(match.captured(1));
        const QString tail = info.command.mid(match.capturedEnd(1));
        QStringList options;
        QString outputName;
        const bool parsed = ngParsePdfCommandTail(tail, file, options, outputName);
        NgQuickAction action;
        action.id = info.id;
        action.label = info.label;
        action.icon = info.icon;
        action.program = QStringLiteral("@pdf-text");
        action.confirm = info.confirm;
        // keep a chosen executable path (relative paths resolve in the file's folder, like the shell action did)
        if (program.contains(QLatin1Char('/')) && program != QLatin1String("pdftotext")) {
            action.pdfProgram = program;
        }
        if (!parsed) {
            action.pdfError = ngTr("The custom PDF text action “%1” cannot run safely: only supported pdftotext options and {file} / {name} / {ext} / {dir} placeholders can be used.",
                                   "L'azione PDF personalizzata «%1» non può essere eseguita in modo sicuro: sono supportati solo le opzioni di pdftotext e i segnaposto {file}, {name}, {ext} e {dir}.")
                                   .arg(info.label);
            return action;
        }
        action.pdfArguments = options;
        action.pdfArgumentsExplicit = true; // an explicit custom command must not gain a default -layout
        action.pdfOutputName = outputName;
        return action;
    }
    // each placeholder becomes its parameter, quoted for where it stands: "$1" outside quotes, ${1} inside double
    // quotes, '"$1"' inside single quotes
    static const QStringList names{QStringLiteral("{file}"), QStringLiteral("{name}"), QStringLiteral("{ext}"), QStringLiteral("{dir}"), QStringLiteral("{choice}")};
    QString command;
    QChar quote; // the open quote, if any
    const QString &source = info.command;
    for (int i = 0; i < source.length(); ++i) {
        const QChar c = source.at(i);
        if (c == QLatin1Char('\\') && quote != QLatin1Char('\'') && i + 1 < source.length()) {
            command += c;
            command += source.at(++i);
            continue;
        }
        if ((c == QLatin1Char('"') || c == QLatin1Char('\'')) && (quote.isNull() || quote == c)) {
            quote = quote.isNull() ? c : QChar();
            command += c;
            continue;
        }
        int which = -1;
        if (c == QLatin1Char('{')) {
            for (int n = 0; n < names.count(); ++n) {
                if (QStringView(source).mid(i).startsWith(names.at(n))) {
                    which = n;
                    break;
                }
            }
        }
        if (which < 0) {
            command += c;
            continue;
        }
        const QString number = QString::number(which + 1);
        command += quote.isNull() ? QStringLiteral("\"$%1\"").arg(number)
            : quote == QLatin1Char('"') ? QStringLiteral("${%1}").arg(number)
                                         : QStringLiteral("'\"$%1\"'").arg(number);
        i += names.at(which).length() - 1;
    }
    NgQuickAction action;
    action.id = info.id;
    action.label = info.label;
    action.icon = info.icon;
    action.program = QStringLiteral("sh");
    action.confirm = info.confirm;
    auto arguments = [&](const QString &choice) {
        return QStringList{QStringLiteral("-c"), command, QStringLiteral("sh"), localPath, file.completeBaseName(), file.suffix(), file.absolutePath(), choice};
    };
    if (!info.choices.isEmpty() && info.command.contains(QLatin1String("{choice}"))) {
        for (const QString &choice : info.choices) {
            action.choices.append({choice, arguments(choice)});
        }
    } else {
        action.arguments = arguments(QString());
    }
    return action;
}

// the order, the switched-off ones and the main one of a list, as the editor left them
QString ngApplyListSettings(QList<NgQuickAction> &list, const QString &kind)
{
    const KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG QuickActions"));
    const QStringList off = group.readEntry(QStringLiteral("Off_") + kind, QStringList());
    const QStringList order = group.readEntry(QStringLiteral("Order_") + kind, QStringList());
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&off](const NgQuickAction &a) {
                                  return off.contains(a.id);
                              }),
               list.end());
    if (!order.isEmpty()) {
        std::stable_sort(list.begin(), list.end(), [&order](const NgQuickAction &a, const NgQuickAction &b) {
            const int ia = order.indexOf(a.id), ib = order.indexOf(b.id);
            return (ia < 0 ? INT_MAX : ia) < (ib < 0 ? INT_MAX : ib);
        });
    }
    return group.readEntry(QStringLiteral("Main_") + kind, QString());
}
} // namespace

static QList<NgQuickAction> ngQuickActionsCompute(const QString &localPath, const QString &mime, const QString &appMime)
{
    QList<NgQuickAction> actions;
    QList<NgQuickAction> archiveActions;
    if (localPath.isEmpty() || mime.isEmpty()) {
        return actions;
    }
    if (mime == QLatin1String("inode/directory")) {
        // a folder: only cut and copy (a click opens it, there is nothing to convert or extract)
        NgQuickAction cut;
        cut.id = QStringLiteral("cut");
        cut.label = ngTr("Cut", "Taglia");
        cut.program = QStringLiteral("@cut");
        cut.icon = QStringLiteral("edit-cut");
        NgQuickAction copy;
        copy.id = QStringLiteral("copy");
        copy.label = ngTr("Copy", "Copia");
        copy.program = QStringLiteral("@copy");
        copy.icon = QStringLiteral("edit-copy");
        QList<NgQuickAction> general{cut, copy, ngPinAction()};
        ngApplyListSettings(general, QStringLiteral("all"));
        return general;
    }
    const QFileInfo info(localPath);
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix();
    const QString lowerSuffix = suffix.toLower();
    const bool isImage = mime.startsWith(QLatin1String("image/")) && !mime.contains(QLatin1String("svg"));
    const QSet<QString> &archives = ngArchiveMimes();
    auto simple = [&actions](const QString &label, const QString &program, const QStringList &arguments) {
        NgQuickAction action;
        action.label = label;
        action.program = program;
        action.arguments = arguments;
        actions.append(action);
    };
    // dolphin-ng: extraction is an archive operation, so it follows the KDE type (the appMime) and not a
    // display-only content type: a content override cannot offer it for a non-archive, nor hide it for an archive.
    // Its own kind and settings stay separate from the content actions (see below).
    const bool archiveGroup = archives.contains(appMime);
    if (archiveGroup) {
        NgQuickAction extract;
        extract.id = QStringLiteral("extract");
        extract.label = ngTr("Extract here", "Estrai qui");
        extract.icon = QStringLiteral("folder-download");
        static const bool hasArk = !QStandardPaths::findExecutable(QStringLiteral("ark")).isEmpty();
        if (hasArk) {
            extract.program = QStringLiteral("ark");
            extract.arguments = {QStringLiteral("--batch"), QStringLiteral("--autosubfolder"), localPath};
        } else {
            extract.program = QStringLiteral("bsdtar");
            extract.arguments = {QStringLiteral("-xf"), localPath, QStringLiteral("--one-top-level=%1").arg(base)};
        }
        archiveActions.append(extract);
    }
    if (isImage) {
        NgQuickAction resize;
        resize.label = ngTr("Resize", "Ridimensiona");
        resize.program = QStringLiteral("magick");
        for (const auto &[label, spec, tag] : {std::make_tuple(QStringLiteral("75 %"), QStringLiteral("75%"), QStringLiteral("75")),
                                               std::make_tuple(QStringLiteral("50 %"), QStringLiteral("50%"), QStringLiteral("50")),
                                               std::make_tuple(QStringLiteral("25 %"), QStringLiteral("25%"), QStringLiteral("25")),
                                               std::make_tuple(ngTr("Width 1920", "Larghezza 1920"), QStringLiteral("1920x>"), QStringLiteral("1920")),
                                               std::make_tuple(ngTr("Width 1280", "Larghezza 1280"), QStringLiteral("1280x>"), QStringLiteral("1280")),
                                               std::make_tuple(ngTr("Width 800", "Larghezza 800"), QStringLiteral("800x>"), QStringLiteral("800"))}) {
            resize.choices.append({label, {localPath, QStringLiteral("-resize"), spec, QStringLiteral("%1-%2.%3").arg(base, tag, suffix)}});
        }
        actions.append(resize);
        if (mime == QLatin1String("image/gif")) {
            simple(ngTr("To MP4", "In MP4"), QStringLiteral("ffmpeg"), {QStringLiteral("-i"), localPath, QStringLiteral("-movflags"), QStringLiteral("faststart"), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), QStringLiteral("-vf"), QStringLiteral("scale=trunc(iw/2)*2:trunc(ih/2)*2"), QStringLiteral("%1.mp4").arg(base)});
        }
    } else if (mime == QLatin1String("application/pdf")) {
        simple(ngTr("To PNG", "In PNG"), QStringLiteral("pdftoppm"), {QStringLiteral("-png"), QStringLiteral("-r"), QStringLiteral("150"), localPath, base});
        // dolphin-ng: text extraction is staged and published by NgActivity's safe worker, never by a plain shell
        // command with a destination next to the source (a PDF named .txt would overwrite itself)
        NgQuickAction extractText;
        extractText.label = ngTr("Extract the text", "Estrai il testo");
        extractText.program = QStringLiteral("@pdf-text");
        actions.append(extractText);
    } else if (mime.startsWith(QLatin1String("audio/"))) {
        // speech to text with ng-transcribe (whisper.cpp, on this computer), when it is installed: the main action
        if (!ngTranscriber().isEmpty()) {
            simple(ngTr("Transcribe", "Trascrivi"), ngTranscriber(), {localPath});
        }
        if (lowerSuffix != QLatin1String("mp3")) {
            simple(ngTr("To MP3", "In MP3"), QStringLiteral("ffmpeg"), {QStringLiteral("-i"), localPath, QStringLiteral("-q:a"), QStringLiteral("2"), QStringLiteral("%1.mp3").arg(base)});
        }
        if (lowerSuffix != QLatin1String("flac")) {
            simple(ngTr("To FLAC", "In FLAC"), QStringLiteral("ffmpeg"), {QStringLiteral("-i"), localPath, QStringLiteral("%1.flac").arg(base)});
        }
    } else if (mime.startsWith(QLatin1String("video/"))) {
        simple(ngTr("To MP4", "In MP4"), QStringLiteral("ffmpeg"), {QStringLiteral("-i"), localPath, QStringLiteral("-c:v"), QStringLiteral("libx264"), QStringLiteral("-crf"), QStringLiteral("23"), QStringLiteral("-c:a"), QStringLiteral("aac"), QStringLiteral("%1.mp4").arg(base)});
        simple(ngTr("Extract the audio (MP3)", "Estrai l'audio (MP3)"), QStringLiteral("ffmpeg"), {QStringLiteral("-i"), localPath, QStringLiteral("-vn"), QStringLiteral("-q:a"), QStringLiteral("2"), QStringLiteral("%1.mp3").arg(base)});
        // the two tracks apart, untouched (copied, no re-encoding): the picture alone in the same kind of file, the
        // sound in a Matroska audio file, which holds any codec; both named after the video, so they sit next to it
        // (two passes: a video without sound still gives its picture; existing files are never overwritten)
        simple(ngTr("Separate audio and video", "Separa audio e video"), QStringLiteral("sh"),
               {QStringLiteral("-c"),
                QStringLiteral("ffmpeg -n -i \"$1\" -map 0:v:0 -c copy -an \"$2\" && if ffprobe -v error -select_streams a -show_entries stream=index -of csv=p=0 \"$1\" | grep -q .; "
                               "then ffmpeg -n -i \"$1\" -map 0:a:0 -c copy -vn \"$3\"; fi"),
                QStringLiteral("sh"), localPath, QStringLiteral("%1 (video).%2").arg(base, suffix), QStringLiteral("%1 (audio).mka").arg(base)});
        if (!ngTranscriber().isEmpty()) {
            simple(ngTr("Transcribe", "Trascrivi"), ngTranscriber(), {localPath});
        }
        simple(ngTr("Frame to PNG", "Fotogramma in PNG"), QStringLiteral("ffmpeg"), {QStringLiteral("-ss"), QStringLiteral("1"), QStringLiteral("-i"), localPath, QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("%1-1s.png").arg(base)});
    }
    // icons; the first action of the kind is the main one
    static const QHash<QString, QString> icons{{ngTr("Resize", "Ridimensiona"), QStringLiteral("view-fullscreen")},
                                               {ngTr("To MP4", "In MP4"), QStringLiteral("video-x-generic")},
                                               {ngTr("Extract here", "Estrai qui"), QStringLiteral("folder-download")},
                                               {ngTr("To PNG", "In PNG"), QStringLiteral("image-x-generic")},
                                               {ngTr("Extract the text", "Estrai il testo"), QStringLiteral("text-plain")},
                                               {ngTr("To MP3", "In MP3"), QStringLiteral("audio-x-generic")},
                                               {ngTr("To FLAC", "In FLAC"), QStringLiteral("audio-x-generic")},
                                               {ngTr("Extract the audio (MP3)", "Estrai l'audio (MP3)"), QStringLiteral("audio-x-generic")},
                                               {ngTr("Frame to PNG", "Fotogramma in PNG"), QStringLiteral("camera-photo")},
                                               {ngTr("Separate audio and video", "Separa audio e video"), QStringLiteral("split")},
                                               {ngTr("Transcribe", "Trascrivi"), QStringLiteral("text-x-generic")}};
    QString contentKind = ngActionKindOf(mime);
    if (contentKind == QLatin1String("archive")) {
        contentKind.clear(); // archive actions follow the KDE type (archiveActions, above)
    }
    static const QHash<QString, QString> ids{{ngTr("Resize", "Ridimensiona"), QStringLiteral("resize")},
                                             {ngTr("Extract here", "Estrai qui"), QStringLiteral("extract")},
                                             {ngTr("To PNG", "In PNG"), QStringLiteral("pdf-png")},
                                             {ngTr("Extract the text", "Estrai il testo"), QStringLiteral("pdf-text")},
                                             {ngTr("To MP3", "In MP3"), QStringLiteral("to-mp3")},
                                             {ngTr("To FLAC", "In FLAC"), QStringLiteral("to-flac")},
                                             {ngTr("Extract the audio (MP3)", "Estrai l'audio (MP3)"), QStringLiteral("video-mp3")},
                                             {ngTr("Frame to PNG", "Fotogramma in PNG"), QStringLiteral("frame")},
                                             {ngTr("Separate audio and video", "Separa audio e video"), QStringLiteral("separate")},
                                             {ngTr("Transcribe", "Trascrivi"), QStringLiteral("transcribe")}};
    for (NgQuickAction &action : actions) {
        action.icon = icons.value(action.label, QStringLiteral("system-run"));
        action.id = action.label == ngTr("To MP4", "In MP4") ? (contentKind == QLatin1String("image") ? QStringLiteral("gif-mp4") : QStringLiteral("to-mp4"))
                                                              : ids.value(action.label);
    }
    // the user's own: those of the kind join its list; those of a pattern follow, in a list of their own. The
    // content actions and the archive actions each keep the settings of their own kind.
    const QString fileName = QFileInfo(localPath).fileName();
    const QList<NgActionInfo> custom = ngCustomActions();
    QString main;
    if (!contentKind.isEmpty()) {
        for (const NgActionInfo &info : custom) {
            if (info.kind == contentKind) {
                actions.append(ngQuickActionFromCustom(info, localPath));
            }
        }
        main = ngApplyListSettings(actions, contentKind);
    }
    if (archiveGroup) {
        for (const NgActionInfo &info : custom) {
            if (info.kind == QLatin1String("archive")) {
                archiveActions.append(ngQuickActionFromCustom(info, localPath));
            }
        }
        const QString archiveMain = ngApplyListSettings(archiveActions, QStringLiteral("archive"));
        if (!archiveMain.isEmpty()) {
            main = archiveMain;
        }
        archiveActions += actions;
        actions = archiveActions;
    }
    QStringList patterns;
    for (const NgActionInfo &info : custom) {
        if (!ngActionKinds().contains(info.kind) && !patterns.contains(info.kind) && ngPatternTakes(info.kind, fileName, mime)) {
            patterns.append(info.kind);
        }
    }
    for (const QString &pattern : std::as_const(patterns)) {
        QList<NgQuickAction> own;
        for (const NgActionInfo &info : custom) {
            if (info.kind == pattern) {
                own.append(ngQuickActionFromCustom(info, localPath));
            }
        }
        const QString patternMain = ngApplyListSettings(own, pattern);
        if (main.isEmpty() && contentKind.isEmpty() && !archiveGroup) {
            main = patternMain;
        }
        actions.append(own);
    }
    // the main one first, with its label: the one the editor marked, otherwise the first
    for (int i = 1; i < actions.count(); ++i) {
        if (!main.isEmpty() && actions.at(i).id == main) {
            actions.move(i, 0);
            break;
        }
    }
    if (!actions.isEmpty()) {
        actions[0].main = true;
    }
    // then the application that opens this type after the default one (a click on the card already opens the
    // default), "open with", and cut / copy (the runner,
    // DolphinView, launches them: "@app" + storage id, "@openwith" = the whole menu). Asked once per KDE type: the
    // applications are those of the type KDE knows, never of a display-only content type.
    static QHash<QString, QList<NgQuickAction>> appsForMime;
    auto apps = appsForMime.constFind(appMime);
    if (apps == appsForMime.constEnd()) {
        QList<NgQuickAction> list;
        const KService::List services = KApplicationTrader::queryByMimeType(appMime);
        QSet<QString> seenIcons; // two launchers of the same program (same icon) would read as a duplicate
        if (!services.isEmpty()) {
            seenIcons.insert(services.constFirst()->icon());
        }
        for (int n = 1; n < services.count() && list.count() < 1; ++n) {
            if (seenIcons.contains(services.at(n)->icon())) {
                continue;
            }
            seenIcons.insert(services.at(n)->icon());
            NgQuickAction action;
            action.id = QStringLiteral("app");
            action.label = ngTr("Open with %1", "Apri con %1").arg(services.at(n)->name());
            action.program = QStringLiteral("@app");
            action.arguments = {services.at(n)->storageId()};
            action.icon = services.at(n)->icon();
            list.append(action);
        }
        NgQuickAction openWith;
        openWith.id = QStringLiteral("openwith");
        openWith.label = ngTr("Open with…", "Apri con…");
        openWith.program = QStringLiteral("@openwith");
        openWith.icon = QStringLiteral("overflow-menu");
        list.append(openWith);
        NgQuickAction cut;
        cut.id = QStringLiteral("cut");
        cut.label = ngTr("Cut", "Taglia");
        cut.program = QStringLiteral("@cut");
        cut.icon = QStringLiteral("edit-cut");
        list.append(cut);
        NgQuickAction copy;
        copy.id = QStringLiteral("copy");
        copy.label = ngTr("Copy", "Copia");
        copy.program = QStringLiteral("@copy");
        copy.icon = QStringLiteral("edit-copy");
        list.append(copy);
        list.append(ngPinAction());
        apps = appsForMime.insert(appMime, list);
    }
    // what every file has, with the user's actions for every file before cut and copy
    QList<NgQuickAction> general = *apps;
    int before = 0;
    while (before < general.count() && general.at(before).id != QLatin1String("cut")) {
        ++before;
    }
    for (const NgActionInfo &info : custom) {
        if (info.kind == QLatin1String("all")) {
            general.insert(before++, ngQuickActionFromCustom(info, localPath));
        }
    }
    ngApplyListSettings(general, QStringLiteral("all"));
    int at = actions.isEmpty() ? 0 : 1;
    for (const NgQuickAction &action : std::as_const(general)) {
        actions.insert(at++, action);
    }
    return actions;
}

namespace
{
NgRowStyle ngRowStyleFromName(const QByteArray &name, NgRowStyle fallback)
{
    return name == "stripe" ? NgRowStyle::Stripe
        : name == "line"    ? NgRowStyle::Line
        : name == "none"    ? NgRowStyle::None
        : name == "open"    ? NgRowStyle::Open
        : name == "card"    ? NgRowStyle::Card
                            : fallback;
}
// the current style: DOLPHIN_NG_ROWS if set, else what was last chosen in the window, else cards
NgRowStyle &ngRowStyleRef()
{
    static NgRowStyle style = NgRowStyle::Card;
    static int generation = -1;
    if (generation != ngSettingsGeneration()) {
        generation = ngSettingsGeneration();
        const QByteArray saved = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG")).readEntry("RowStyle", QByteArray("card")).toLower();
        style = ngRowStyleFromName(qgetenv("DOLPHIN_NG_ROWS").toLower(), ngRowStyleFromName(saved, NgRowStyle::Card));
    }
    return style;
}
}

NgRowStyle ngRowStyle()
{
    return ngRowStyleRef();
}

void setNgRowStyle(NgRowStyle style)
{
    ngRowStyleRef() = style;
    static const char *const names[] = {"stripe", "card", "line", "none", "open"};
    KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG"));
    group.writeEntry("RowStyle", QByteArray(names[int(style)]));
    group.sync();
}

bool ngTwoLineList()
{
    const bool columns = ngSetting("LIST").toLower() == QLatin1String("columns");
    return !columns && QGuiApplication::layoutDirection() == Qt::LeftToRight;
}

QColor ngCategoryTint(NgKind::Category category)
{
    static const QColor tints[NgKind::CategoryCount] = {QColor(201, 205, 213), QColor(195, 164, 230), QColor(143, 188, 230), QColor(127, 214, 168), QColor(230, 183, 122),
                                                        QColor(127, 208, 193), QColor(230, 164, 200), QColor(240, 163, 154), QColor(176, 181, 191)};
    return tints[category];
}

QColor ngKindPillColour(const NgKind &kind)
{
    // (each checked for white writing over it: 4.8:1 the lowest, PDF's)
    static const QHash<QString, QColor> own{
        {QStringLiteral("PDF"), QColor(0xD7, 0x32, 0x2B)},
        {QStringLiteral("DOC"), QColor(0x2B, 0x5F, 0xB4)},  {QStringLiteral("DOCX"), QColor(0x2B, 0x5F, 0xB4)}, {QStringLiteral("ODT"), QColor(0x2B, 0x5F, 0xB4)},
        {QStringLiteral("RTF"), QColor(0x2B, 0x5F, 0xB4)},  {QStringLiteral("XLS"), QColor(0x1E, 0x7A, 0x47)},  {QStringLiteral("XLSX"), QColor(0x1E, 0x7A, 0x47)},
        {QStringLiteral("ODS"), QColor(0x1E, 0x7A, 0x47)},  {QStringLiteral("CSV"), QColor(0x1E, 0x7A, 0x47)},  {QStringLiteral("TSV"), QColor(0x1E, 0x7A, 0x47)},
        {QStringLiteral("PPT"), QColor(0xC8, 0x47, 0x1F)},  {QStringLiteral("PPTX"), QColor(0xC8, 0x47, 0x1F)}, {QStringLiteral("ODP"), QColor(0xC8, 0x47, 0x1F)},
        {QStringLiteral("TXT"), QColor(0x56, 0x65, 0x7A)},  {QStringLiteral("MD"), QColor(0x56, 0x65, 0x7A)},   {QStringLiteral("LOG"), QColor(0x56, 0x65, 0x7A)},
        {QStringLiteral("EPUB"), QColor(0x6E, 0x56, 0xB0)}, {QStringLiteral("SVG"), QColor(0xB8, 0x54, 0x1B)},  {QStringLiteral("GIF"), QColor(0x8E, 0x3F, 0xB5)},
        {QStringLiteral("HTML"), QColor(0xC9, 0x43, 0x1E)}, {QStringLiteral("CSS"), QColor(0x2B, 0x5F, 0xB4)},  {QStringLiteral("JS"), QColor(0x8A, 0x6D, 0x00)},
        {QStringLiteral("TS"), QColor(0x2F, 0x6C, 0xA3)},   {QStringLiteral("PY"), QColor(0x2F, 0x6C, 0xA3)},   {QStringLiteral("RS"), QColor(0xB5, 0x56, 0x0A)},
        {QStringLiteral("RPM"), QColor(0xB8, 0x1D, 0x4F)},  {QStringLiteral("DEB"), QColor(0xA3, 0x00, 0x2F)},  {QStringLiteral("EXE"), QColor(0x0A, 0x63, 0xAE)},
        {QStringLiteral("MSI"), QColor(0x0A, 0x63, 0xAE)},  {QStringLiteral("ISO"), QColor(0x4E, 0x61, 0x70)},  {QStringLiteral("IMG"), QColor(0x4E, 0x61, 0x70)},
        {QStringLiteral("APK"), QColor(0x23, 0x82, 0x4B)},  {QStringLiteral("JAR"), QColor(0xB5, 0x56, 0x0A)},  {QStringLiteral("DIR"), QColor(0x4D, 0x6D, 0x99)},
        {QStringLiteral("MP4"), QColor(0xC2, 0x41, 0x0C)},  {QStringLiteral("MKV"), QColor(0xC2, 0x41, 0x0C)},  {QStringLiteral("WEBM"), QColor(0xC2, 0x41, 0x0C)},
        {QStringLiteral("AVI"), QColor(0xC2, 0x41, 0x0C)},  {QStringLiteral("MOV"), QColor(0xC2, 0x41, 0x0C)},
    };
    if (const auto found = own.constFind(kind.sigla); found != own.constEnd()) {
        return *found;
    }
    switch (kind.category) {
    case NgKind::Folder:
        return QColor(0x4D, 0x6D, 0x99);
    case NgKind::Image:
        return QColor(0x7A, 0x4F, 0xC0);
    case NgKind::Document:
        return QColor(0x2B, 0x5F, 0xB4);
    case NgKind::Sheet:
        return QColor(0x1E, 0x7A, 0x47);
    case NgKind::Archive:
        return QColor(0x9A, 0x5B, 0x12);
    case NgKind::Media:
        return QColor(0xB5, 0x23, 0x5E); // (music; films have their own above)
    case NgKind::Data:
        return QColor(0x0E, 0x7A, 0x6C);
    case NgKind::Package:
        return QColor(0x4E, 0x61, 0x70);
    default:
        return QColor(0x5F, 0x66, 0x73);
    }
}

namespace
{
// dolphin-ng: what a MIME type says of a file's kind, and the short label to write on it when the name has no
// extension of its own. A plain table, read while painting: nothing here may read a file or build a QMimeDatabase,
// and a lookup costs one hash of the string.
struct NgMimeKind {
    NgKind::Category category;
    const char *sigla;
};

const QHash<QString, NgMimeKind> &ngMimeKinds()
{
    // Only the types that say more than their family does; image/, video/, audio/ and text/ are read from the name
    // of the type below the table. The label is what the file gets when it has no extension: the usual abbreviation,
    // so that the badges stay familiar.
    static const QHash<QString, NgMimeKind> kinds{
        // documents
        {QStringLiteral("application/pdf"), {NgKind::Document, "PDF"}},
        {QStringLiteral("application/msword"), {NgKind::Document, "DOC"}},
        {QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document"), {NgKind::Document, "DOCX"}},
        {QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.template"), {NgKind::Document, "DOTX"}},
        {QStringLiteral("application/vnd.oasis.opendocument.text"), {NgKind::Document, "ODT"}},
        {QStringLiteral("application/vnd.oasis.opendocument.text-template"), {NgKind::Document, "OTT"}},
        {QStringLiteral("application/rtf"), {NgKind::Document, "RTF"}},
        {QStringLiteral("text/rtf"), {NgKind::Document, "RTF"}},
        {QStringLiteral("application/epub+zip"), {NgKind::Document, "EPUB"}},
        {QStringLiteral("application/vnd.ms-powerpoint"), {NgKind::Document, "PPT"}},
        {QStringLiteral("application/vnd.openxmlformats-officedocument.presentationml.presentation"), {NgKind::Document, "PPTX"}},
        {QStringLiteral("application/vnd.oasis.opendocument.presentation"), {NgKind::Document, "ODP"}},
        {QStringLiteral("application/vnd.ms-outlook"), {NgKind::Document, "MSG"}},
        {QStringLiteral("message/rfc822"), {NgKind::Document, "EML"}},
        // (plain text and Markdown count as documents, as their extensions do)
        {QStringLiteral("text/plain"), {NgKind::Document, "TXT"}},
        {QStringLiteral("text/markdown"), {NgKind::Document, "MD"}},
        {QStringLiteral("text/x-markdown"), {NgKind::Document, "MD"}},
        // sheets
        {QStringLiteral("application/vnd.ms-excel"), {NgKind::Sheet, "XLS"}},
        {QStringLiteral("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"), {NgKind::Sheet, "XLSX"}},
        {QStringLiteral("application/vnd.oasis.opendocument.spreadsheet"), {NgKind::Sheet, "ODS"}},
        {QStringLiteral("text/csv"), {NgKind::Sheet, "CSV"}},
        {QStringLiteral("text/tab-separated-values"), {NgKind::Sheet, "TSV"}},
        // archives
        {QStringLiteral("application/zip"), {NgKind::Archive, "ZIP"}},
        {QStringLiteral("application/x-tar"), {NgKind::Archive, "TAR"}},
        {QStringLiteral("application/x-7z-compressed"), {NgKind::Archive, "7Z"}},
        {QStringLiteral("application/vnd.rar"), {NgKind::Archive, "RAR"}},
        {QStringLiteral("application/x-rar"), {NgKind::Archive, "RAR"}},
        {QStringLiteral("application/x-rar-compressed"), {NgKind::Archive, "RAR"}},
        {QStringLiteral("application/gzip"), {NgKind::Archive, "GZ"}},
        {QStringLiteral("application/x-gzip"), {NgKind::Archive, "GZ"}},
        {QStringLiteral("application/x-bzip2"), {NgKind::Archive, "BZ2"}},
        {QStringLiteral("application/x-xz"), {NgKind::Archive, "XZ"}},
        {QStringLiteral("application/zstd"), {NgKind::Archive, "ZST"}},
        {QStringLiteral("application/x-zstd"), {NgKind::Archive, "ZST"}},
        {QStringLiteral("application/x-compressed-tar"), {NgKind::Archive, "TGZ"}},
        {QStringLiteral("application/x-tgz"), {NgKind::Archive, "TGZ"}},
        {QStringLiteral("application/x-xz-compressed-tar"), {NgKind::Archive, "TXZ"}},
        {QStringLiteral("application/x-bzip1-compressed-tar"), {NgKind::Archive, "TBZ"}},
        {QStringLiteral("application/x-bzip2-compressed-tar"), {NgKind::Archive, "TBZ"}},
        {QStringLiteral("application/x-zstd-compressed-tar"), {NgKind::Archive, "TZST"}},
        // packages
        {QStringLiteral("application/x-rpm"), {NgKind::Package, "RPM"}},
        {QStringLiteral("application/vnd.debian.binary-package"), {NgKind::Package, "DEB"}},
        {QStringLiteral("application/x-iso9660-image"), {NgKind::Package, "ISO"}},
        {QStringLiteral("application/x-msdownload"), {NgKind::Package, "EXE"}},
        {QStringLiteral("application/x-msi"), {NgKind::Package, "MSI"}},
        {QStringLiteral("application/vnd.android.package-archive"), {NgKind::Package, "APK"}},
        {QStringLiteral("application/java-archive"), {NgKind::Package, "JAR"}},
        {QStringLiteral("application/x-apple-diskimage"), {NgKind::Package, "DMG"}},
        // programs: the ones a name can hide (an ELF binary called .pdf, a library called .png)
        {QStringLiteral("application/x-executable"), {NgKind::Package, "ELF"}},
        {QStringLiteral("application/x-pie-executable"), {NgKind::Package, "ELF"}},
        {QStringLiteral("application/x-sharedlib"), {NgKind::Package, "SO"}},
        {QStringLiteral("application/x-object"), {NgKind::Package, "O"}},
        // data
        {QStringLiteral("application/json"), {NgKind::Data, "JSON"}},
        {QStringLiteral("application/xml"), {NgKind::Data, "XML"}},
        {QStringLiteral("text/xml"), {NgKind::Data, "XML"}},
        {QStringLiteral("application/x-yaml"), {NgKind::Data, "YAML"}},
        {QStringLiteral("application/yaml"), {NgKind::Data, "YAML"}},
        {QStringLiteral("text/yaml"), {NgKind::Data, "YAML"}},
        {QStringLiteral("application/toml"), {NgKind::Data, "TOML"}},
        {QStringLiteral("text/html"), {NgKind::Data, "HTML"}},
        {QStringLiteral("text/css"), {NgKind::Data, "CSS"}},
        {QStringLiteral("text/javascript"), {NgKind::Data, "JS"}},
        {QStringLiteral("application/javascript"), {NgKind::Data, "JS"}},
        {QStringLiteral("application/x-sh"), {NgKind::Data, "SH"}},
        {QStringLiteral("application/x-shellscript"), {NgKind::Data, "SH"}},
        {QStringLiteral("application/sql"), {NgKind::Data, "SQL"}},
        {QStringLiteral("text/x-sql"), {NgKind::Data, "SQL"}},
        {QStringLiteral("text/x-python"), {NgKind::Data, "PY"}},
        {QStringLiteral("text/x-csrc"), {NgKind::Data, "C"}},
        {QStringLiteral("text/x-c++src"), {NgKind::Data, "CPP"}},
        {QStringLiteral("text/x-rust"), {NgKind::Data, "RS"}},
        {QStringLiteral("text/x-java"), {NgKind::Data, "JAVA"}},
        {QStringLiteral("text/x-php"), {NgKind::Data, "PHP"}},
        {QStringLiteral("application/x-php"), {NgKind::Data, "PHP"}},
        {QStringLiteral("text/x-log"), {NgKind::Data, "LOG"}},
        {QStringLiteral("text/x-makefile"), {NgKind::Data, "MAKE"}},
        // media whose type name alone would not read as a label
        {QStringLiteral("application/ogg"), {NgKind::Media, "OGG"}},
        {QStringLiteral("audio/ogg"), {NgKind::Media, "OGG"}},
        {QStringLiteral("audio/mpeg"), {NgKind::Media, "MP3"}},
        {QStringLiteral("audio/vnd.wave"), {NgKind::Media, "WAV"}},
        {QStringLiteral("audio/x-wav"), {NgKind::Media, "WAV"}},
        {QStringLiteral("video/x-matroska"), {NgKind::Media, "MKV"}},
        {QStringLiteral("video/quicktime"), {NgKind::Media, "MOV"}},
        {QStringLiteral("video/x-msvideo"), {NgKind::Media, "AVI"}},
    };
    return kinds;
}

// dolphin-ng: the label a type in the table above gives, or nullptr when it is not there (its family then names it).
const char *ngMimeTableLabel(const QString &mime)
{
    const QHash<QString, NgMimeKind> &kinds = ngMimeKinds();
    const auto it = kinds.constFind(mime);
    return it != kinds.constEnd() ? it->sigla : nullptr;
}

// dolphin-ng: the family a type belongs to, as its usual extensions name it, so that a photo.jpg that is really a PNG
// (or a source.tar.gz that is really a ZIP) does not keep a label that lies. Types not named here say nothing more
// than their category, and are trusted.
const char *ngMimeFamily(const QString &mime)
{
    // the formats whose usual extension says the family better than the type's name does; the rest take the label
    // of the table above (a PDF is a PDF, a text is TXT)
    static const QHash<QString, const char *> families{
        {QStringLiteral("image/jpeg"), "JPG"},
        {QStringLiteral("image/png"), "PNG"},
        {QStringLiteral("image/gif"), "GIF"},
        {QStringLiteral("image/webp"), "WEBP"},
        {QStringLiteral("image/bmp"), "BMP"},
        {QStringLiteral("image/tiff"), "TIF"},
        {QStringLiteral("image/svg+xml"), "SVG"},
        {QStringLiteral("image/avif"), "AVIF"},
        {QStringLiteral("image/heic"), "HEIC"},
        {QStringLiteral("image/x-icon"), "ICO"},
        {QStringLiteral("image/vnd.microsoft.icon"), "ICO"},
        {QStringLiteral("image/x-xcf"), "XCF"},
        {QStringLiteral("image/x-krita"), "KRA"},
        {QStringLiteral("audio/mpeg"), "MP3"},
        {QStringLiteral("audio/flac"), "FLAC"},
        {QStringLiteral("audio/ogg"), "OGG"},
        {QStringLiteral("audio/vnd.wave"), "WAV"},
        {QStringLiteral("audio/x-wav"), "WAV"},
        {QStringLiteral("audio/mp4"), "M4A"},
        {QStringLiteral("audio/x-m4a"), "M4A"},
        {QStringLiteral("video/mp4"), "MP4"},
        {QStringLiteral("video/webm"), "WEBM"},
        {QStringLiteral("video/x-matroska"), "MKV"},
        {QStringLiteral("video/quicktime"), "MOV"},
        {QStringLiteral("video/x-msvideo"), "AVI"},
        {QStringLiteral("application/zip"), "ZIP"},
        {QStringLiteral("application/gzip"), "GZ"},
        {QStringLiteral("application/x-gzip"), "GZ"},
        {QStringLiteral("application/x-xz"), "XZ"},
        {QStringLiteral("application/x-bzip2"), "BZ2"},
        {QStringLiteral("application/zstd"), "ZST"},
        {QStringLiteral("application/x-zstd"), "ZST"},
        {QStringLiteral("application/x-tar"), "TAR"},
        {QStringLiteral("application/x-7z-compressed"), "7Z"},
        {QStringLiteral("application/vnd.rar"), "RAR"},
        {QStringLiteral("application/x-rar"), "RAR"},
        {QStringLiteral("application/x-rar-compressed"), "RAR"},
        // the programs: a shared library told from an executable is not a change of kind
        {QStringLiteral("application/x-executable"), "ELF"},
        {QStringLiteral("application/x-pie-executable"), "ELF"},
        {QStringLiteral("application/x-sharedlib"), "ELF"},
        {QStringLiteral("application/x-ms-ne-executable"), "EXE"},
        {QStringLiteral("application/vnd.microsoft.portable-executable"), "EXE"},
    };
    const auto it = families.constFind(mime);
    if (it != families.constEnd()) {
        return it.value();
    }
    return ngMimeTableLabel(mime);
}

// the family an extension belongs to when its own letters do not say it ("jpeg" and "jpg" are one, "tgz" and "gz" too)
const char *ngExtensionFamily(const QString &ext)
{
    static const QHash<QString, const char *> families{
        {QStringLiteral("jpeg"), "JPG"},
        {QStringLiteral("tif"), "TIF"},
        {QStringLiteral("tgz"), "GZ"},
        {QStringLiteral("txz"), "XZ"},
        {QStringLiteral("tbz"), "BZ2"},
        {QStringLiteral("tzst"), "ZST"},
        {QStringLiteral("opus"), "OGG"},
        {QStringLiteral("yml"), "YAML"},
        {QStringLiteral("mjs"), "JS"},
    };
    const auto it = families.constFind(ext);
    return it != families.constEnd() ? it.value() : nullptr;
}

// dolphin-ng: whether the type is the one the name's extension stands for (no family known: the name is trusted)
bool ngExtensionAgrees(const QString &ext, const QString &sigla, const QString &mime)
{
    const char *family = ngMimeFamily(mime);
    if (!family) {
        return true;
    }
    const char *own = ngExtensionFamily(ext);
    return own ? qstrcmp(own, family) == 0 : sigla == QLatin1String(family);
}

// dolphin-ng: the kind a MIME type tells, or Other when it says nothing Dolphin NG knows (the name then decides).
NgKind::Category ngMimeCategory(const QString &mime)
{
    const QHash<QString, NgMimeKind> &kinds = ngMimeKinds();
    const auto it = kinds.constFind(mime);
    if (it != kinds.constEnd()) {
        return it->category;
    }
    // the families whose name is enough, for the types not listed one by one (a new picture format, a codec)
    if (mime.startsWith(QLatin1String("image/"))) {
        return NgKind::Image;
    }
    if (mime.startsWith(QLatin1String("video/")) || mime.startsWith(QLatin1String("audio/"))) {
        return NgKind::Media;
    }
    if (mime.startsWith(QLatin1String("text/"))) {
        return NgKind::Data;
    }
    return NgKind::Other;
}

// dolphin-ng: the label of a file whose name has no extension that fits, from its MIME type: the table above, or the
// type's own name where it reads as one ("image/png" gives PNG, "audio/x-flac" FLAC).
QString ngMimeSigla(const QString &mime)
{
    const QHash<QString, NgMimeKind> &kinds = ngMimeKinds();
    const auto it = kinds.constFind(mime);
    if (it != kinds.constEnd()) {
        return QString::fromLatin1(it->sigla);
    }
    QString label = mime.mid(mime.indexOf(QLatin1Char('/')) + 1);
    const int plus = label.indexOf(QLatin1Char('+')); // "svg+xml" says no more than "svg"
    if (plus > 0) {
        label.truncate(plus);
    }
    // a text/x-* type Dolphin NG has no label for is not a format whose subtype makes a badge: a "MAKEF" cut from
    // "makefile" says nothing (and an explicit entry can still name one, see text/x-makefile above)
    if (mime.startsWith(QLatin1String("text/x-"))) {
        return QStringLiteral("FILE");
    }
    if (label.startsWith(QLatin1String("x-"))) {
        label.remove(0, 2);
    } else if (label.startsWith(QLatin1String("vnd."))) {
        label.remove(0, 4);
    }
    QString letters;
    for (const QChar c : std::as_const(label)) {
        if (c.isLetterOrNumber()) {
            letters.append(c.toUpper());
            if (letters.size() == 5) {
                break;
            }
        }
    }
    return letters.isEmpty() ? QStringLiteral("FILE") : letters;
}
} // namespace

QString ngMimeIconName(const QString &mime)
{
    if (mime.isEmpty()) {
        return QString();
    }
    const QMimeType type = QMimeDatabase().mimeTypeForName(mime);
    if (!type.isValid()) {
        return QString();
    }
    QString icon = type.iconName();
    if (!QIcon::hasThemeIcon(icon)) {
        icon = type.genericIconName();
    }
    return icon;
}

QString ngMimeComment(const QString &mime)
{
    if (mime.isEmpty()) {
        return QString();
    }
    const QMimeType type = QMimeDatabase().mimeTypeForName(mime);
    return type.isValid() ? type.comment() : QString();
}

qint64 ngModifiedMs(const KFileItem &item)
{
    const KIO::UDSEntry entry = item.entry();
    const qint64 secs = entry.numberValue(KIO::UDSEntry::UDS_MODIFICATION_TIME, -1);
#if KIO_VERSION >= QT_VERSION_CHECK(6, 24, 0)
    if (secs >= 0 && entry.contains(KIO::UDSEntry::UDS_MODIFICATION_TIME_NS_OFFSET)) {
        return secs * 1000LL + entry.numberValue(KIO::UDSEntry::UDS_MODIFICATION_TIME_NS_OFFSET, 0) / 1000000LL;
    }
#endif
    const QDateTime when = item.time(KFileItem::ModificationTime);
    if (when.isValid()) {
        return when.toMSecsSinceEpoch();
    }
    return secs >= 0 ? secs * 1000LL : 0;
}

// dolphin-ng: whether the type read from a file's contents says more than the one its name told. Only types whose
// family Dolphin NG knows are compared: a specific type it does not know (a font, a scripting language, a library) is
// trusted, because a content scan finds a hundred true types in a system directory and is right about almost none of
// the specific ones. A type inside another (a .docx is a zip) keeps its own name; the name is the more precise one.
// dolphin-ng: formats that are ZIP containers but whose own type shared-mime-info may no longer declare as
// inheriting application/zip (e.g. ODT in shared-mime-info 2.5.1): a content scan seeing ZIP must not replace them.
static bool ngIsZipContainerMime(const QString &mime)
{
    if (mime == QLatin1String("application/epub+zip") || mime == QLatin1String("application/java-archive")) {
        return true;
    }
    return mime.startsWith(QLatin1String("application/vnd.oasis.opendocument."))
        || mime.startsWith(QLatin1String("application/vnd.openxmlformats-officedocument."));
}

bool ngContentTypeWins(const QString &nameMime, const QString &contentMime)
{
    if (contentMime.isEmpty() || contentMime == nameMime) {
        return false;
    }
    if (contentMime == QLatin1String("application/octet-stream") || contentMime == QLatin1String("application/x-zerosize")) {
        return false; // it says that nothing is known, not what the file is
    }
    static QMimeDatabase database;
    const QMimeType byName = database.mimeTypeForName(nameMime);
    if (byName.isValid() && byName.inherits(contentMime)) {
        return false;
    }
    if ((contentMime == QLatin1String("application/zip") || contentMime == QLatin1String("application/x-zip-compressed")) && ngIsZipContainerMime(nameMime)) {
        return false; // the name says which ZIP-based document/package it is
    }
    // a text type is only a guess: a README.md beginning with <h1> is not an HTML page, a .js beginning with a comment
    // is not C. The name tells the text types apart; a PDF named .txt is not text at all, and is still caught below.
    if (byName.inherits(QStringLiteral("text/plain")) && database.mimeTypeForName(contentMime).inherits(QStringLiteral("text/plain"))) {
        return false;
    }
    if (nameMime.isEmpty() || nameMime == QLatin1String("application/octet-stream")) {
        return true; // the name told nothing: whatever the contents say is more
    }
    const char *nameFamily = ngMimeFamily(nameMime);
    const char *contentFamily = ngMimeFamily(contentMime);
    return nameFamily && contentFamily && qstrcmp(nameFamily, contentFamily) != 0;
}

NgKind ngKindFor(const QString &name, bool isDir, const QString &mime)
{
    auto kind = [](const QString &sigla, NgKind::Category category) {
        // a few types have a colour everybody knows them by, whatever their category: PDF red, slides orange, RPM crimson
        static const QHash<QString, QColor> own{{QStringLiteral("PDF"), QColor(238, 108, 98)},
                                                {QStringLiteral("PPT"), QColor(238, 150, 104)},
                                                {QStringLiteral("PPTX"), QColor(238, 150, 104)},
                                                {QStringLiteral("ODP"), QColor(238, 150, 104)},
                                                {QStringLiteral("RPM"), QColor(214, 72, 104)}}; // a crimson: red, but not the PDF red
        const auto colour = own.constFind(sigla);
        return NgKind{sigla, colour != own.constEnd() ? *colour : ngCategoryTint(category), category};
    };
    if (isDir) {
        return kind(QStringLiteral("DIR"), NgKind::Folder);
    }
    const QString lower = name.toLower();
    static const QList<std::pair<QString, QString>> compound{{QStringLiteral(".tar.gz"), QStringLiteral("TGZ")},
                                                             {QStringLiteral(".tar.xz"), QStringLiteral("TXZ")},
                                                             {QStringLiteral(".tar.bz2"), QStringLiteral("TBZ")},
                                                             {QStringLiteral(".tar.zst"), QStringLiteral("TZST")}};
    // the name's own label and its category, found once: the MIME type may overrule the category, and the label too
    // where the name lies about what the file holds
    QString sigla;
    QString ext;
    NgKind::Category byName = NgKind::Other;
    bool compoundName = false;
    for (const auto &entry : compound) {
        if (lower.endsWith(entry.first)) {
            sigla = entry.second;
            byName = NgKind::Archive;
            compoundName = true;
            break;
        }
    }
    if (sigla.isEmpty()) {
        const int dot = lower.lastIndexOf(QLatin1Char('.'));
        ext = (dot > 0 && dot < lower.size() - 1) ? lower.mid(dot + 1) : QString();
        if (!ext.isEmpty() && ext.size() <= 5) {
            sigla = ext.toUpper();
            static const QSet<QString> images{"png", "jpg", "jpeg", "gif", "webp", "svg", "bmp", "tif", "tiff", "heic", "avif", "ico", "xcf", "kra"};
            static const QSet<QString> documents{"pdf", "doc", "docx", "odt", "rtf", "txt", "md", "epub", "ppt", "pptx", "odp", "msg", "eml"};
            static const QSet<QString> sheets{"xls", "xlsx", "ods", "csv", "tsv"};
            static const QSet<QString> archives{"zip", "gz", "tgz", "txz", "tbz", "tzst", "xz", "bz2", "7z", "rar", "tar", "zst"};
            static const QSet<QString> medias{"mp3", "flac", "ogg", "wav", "m4a", "opus", "mp4", "mkv", "webm", "avi", "mov"};
            static const QSet<QString>
                datas{"json", "xml", "yaml", "yml", "toml", "ini", "conf", "html", "css", "js", "mjs", "ts", "py", "rs", "c", "cpp", "h", "sh", "sql", "log"};
            static const QSet<QString> packages{"rpm", "deb", "exe", "msi", "iso", "img", "apk", "jar"};
            byName = images.contains(ext) ? NgKind::Image
                : documents.contains(ext) ? NgKind::Document
                : sheets.contains(ext)    ? NgKind::Sheet
                : archives.contains(ext)  ? NgKind::Archive
                : medias.contains(ext)    ? NgKind::Media
                : datas.contains(ext)     ? NgKind::Data
                : packages.contains(ext)  ? NgKind::Package
                                          : NgKind::Other;
        }
    }
    // dolphin-ng: the type the file itself declares decides its kind when it is worth something (a name without an
    // extension, or with one that lies, is then not "other"). The name gives the label where it does not lie (a .md
    // stays MD, an archive stays TGZ); where the type says otherwise (a PDF named .txt) the badge tells what the file
    // holds, not what it is called. "application/octet-stream" says only that nothing better was known.
    if (!mime.isEmpty() && mime != QLatin1String("application/octet-stream")) {
        const NgKind::Category byMime = ngMimeCategory(mime);
        if (byMime != NgKind::Other) {
            bool honest = false;
            NgKind::Category category = byMime;
            if (!sigla.isEmpty()) {
                const char *label = ngMimeTableLabel(mime);
                if (label && sigla == QLatin1String(label)) {
                    honest = true; // the type says exactly what the name says
                } else if (compoundName) {
                    // a .tar.gz keeps TGZ only when the file is a tar compressed the way its name says
                    const char *family = ngMimeFamily(mime);
                    const char *expected = sigla == QLatin1String("TGZ") ? "GZ"
                        : sigla == QLatin1String("TXZ")                  ? "XZ"
                        : sigla == QLatin1String("TBZ")                  ? "BZ2"
                                                                         : "ZST";
                    honest = byMime == NgKind::Archive && family && qstrcmp(family, expected) == 0;
                } else if (mime.startsWith(QLatin1String("text/"))) {
                    // Text types look alike inside: the name is what tells a .rb from a .go, a .log from a .txt. A
                    // document whose name is known and whose type is plain text is not what its name says any more.
                    honest = byName == NgKind::Data || byName == NgKind::Sheet || ((byName == NgKind::Other || byName == NgKind::Document) && !label);
                    if (mime == QLatin1String("text/plain")) {
                        // "text/plain" is too weak to overrule a known data/sheet extension (a .conf or .csv is still
                        // Data/Sheet), and an unknown extension keeps its own label instead of becoming TXT
                        if (byName == NgKind::Data || byName == NgKind::Sheet) {
                            category = byName;
                        } else if (byName == NgKind::Other && !sigla.isEmpty()) {
                            honest = true;
                        }
                    }
                } else {
                    // Outside the writing kinds the category says it: a picture named .doc is not a document — and
                    // where the type names a format of its own, the name must be that format (a .jpg that is a PNG
                    // is one no more). An extension the type does not know (.cr2) is more precise than the family;
                    // known aliases (.yml -> YAML, .jpeg -> JPG) keep the extension as the label.
                    honest = (byName == NgKind::Other && !label) || (byName == byMime && ngExtensionAgrees(ext, sigla, mime));
                }
            }
            return kind(honest ? sigla : ngMimeSigla(mime), category);
        }
    }
    if (sigla.isEmpty()) {
        return kind(QStringLiteral("FILE"), NgKind::Other);
    }
    return kind(sigla, byName);
}

// dolphin-ng: "oggi", "ieri", "7 giorni fa", "2 anni fa"
QColor ngTagColour(const QString &tag)
{
    // (a hash of our own: qHash is seeded anew in every process, and a tag would change colour each start)
    static const QColor colours[] = {QColor(0xe0, 0x5a, 0x5a), QColor(0xe8, 0x8a, 0x2e), QColor(0xd4, 0xa5, 0x17), QColor(0x4c, 0xa8, 0x5a),
                                     QColor(0x2a, 0xa1, 0x98), QColor(0x3d, 0x8b, 0xe0), QColor(0x7b, 0x6c, 0xe0), QColor(0xc8, 0x5a, 0xb4)};
    quint32 hash = 2166136261u;
    for (const QChar c : tag.trimmed().toLower()) {
        hash = (hash ^ c.unicode()) * 16777619u;
    }
    return colours[hash % (sizeof(colours) / sizeof(colours[0]))];
}

QStringList ngFileTags(const QString &path)
{
    if (path.isEmpty()) {
        return {};
    }
    KFileMetaData::UserMetaData data(path);
    if (!data.isSupported()) {
        return {};
    }
    return data.tags();
}

NgMadeFrom ngFileMadeFrom(const QString &path)
{
    NgMadeFrom made;
    if (path.isEmpty()) {
        return made;
    }
    KFileMetaData::UserMetaData data(path);
    if (data.isSupported()) {
        made.source = data.attribute(QStringLiteral("dolphin-ng.made-from"));
        made.action = data.attribute(QStringLiteral("dolphin-ng.made-by"));
    }
    return made;
}

void ngSetFileMadeFrom(const QString &path, const QString &source, const QString &action)
{
    KFileMetaData::UserMetaData data(path);
    if (!path.isEmpty() && data.isSupported()) {
        data.setAttribute(QStringLiteral("dolphin-ng.made-from"), source);
        data.setAttribute(QStringLiteral("dolphin-ng.made-by"), action);
    }
}

QString ngAgoText(const QDateTime &when)
{
    const qint64 days = when.date().daysTo(QDate::currentDate());
    if (days <= 0) {
        return ngTr("today", "oggi");
    }
    if (days == 1) {
        return ngTr("yesterday", "ieri");
    }
    if (days < 365) {
        return ngTrn(days, "%1 day ago", "%1 days ago", "%1 giorno fa", "%1 giorni fa").arg(days);
    }
    const qint64 years = days / 365;
    return ngTrn(years, "%1 year ago", "%1 years ago", "%1 anno fa", "%1 anni fa").arg(years);
}

void KItemListWidget::ngSettingsChanged()
{
    update();
}

int KItemListWidget::ngActionAt(const QPointF &pos) const
{
    Q_UNUSED(pos)
    return 0;
}

QString KItemListWidget::ngActionIdAt(const QPointF &pos) const
{
    Q_UNUSED(pos)
    return QString();
}

static bool s_ngAurora = false;

bool ngAurora()
{
    return s_ngAurora;
}

void ngSetAurora(bool aurora)
{
    if (s_ngAurora == aurora) {
        return;
    }
    s_ngAurora = aurora;
    // The bars build their style sheet from the look when they are made, which is before the window has read it (and,
    // when a global theme is applied, the decoration's name comes last): the sheet stayed the plain look's, and the
    // button of an open menu was a solid block a tone apart from its glass menu. They build it again now
    const auto widgets = QApplication::allWidgets();
    for (QWidget *widget : widgets) {
        if (widget->objectName() == QLatin1String("ngSortBar")) {
            QEvent change(QEvent::PaletteChange);
            QApplication::sendEvent(widget, &change);
        }
    }
}

static int s_ngAuroraPanel = 5;
static int s_ngAuroraButton = 7;
static bool s_ngAuroraFull = false;
static bool s_ngAccentTint = true; // Breeze NG's "Text and light surfaces tinged by the accent" (AccentTint)

static int s_ngTextShadow = -1; // -1: not read yet
static int s_ngAuroraBodyOpacity = 60;

static void ngReadTextShadow(const KConfigGroup &common)
{
    const QString mode = common.readEntry("TextShadow", QStringLiteral("LowContrast"));
    s_ngTextShadow = mode == QLatin1String("Never") ? 0 : mode == QLatin1String("Always") ? 2 : 1;
    // (-1, the default: Breeze NG's preset of the scheme, 60 on a dark one and 40 on a light one)
    const int body = common.readEntry("AuroraBodyOpacity", -1);
    const bool darkScheme = QGuiApplication::palette().color(QPalette::Window).lightnessF() < 0.5;
    s_ngAuroraBodyOpacity = body < 0 ? (darkScheme ? 60 : 40) : qBound(10, body, 100);
    // (the airier glass, Breeze NG's "Light" decoration themes on a dark scheme, is 22 points thinner: the same
    // reckoning as the sidebar's own glass in DolphinDockWidget, or the shadow was judged for a denser glass than
    // the one the text stands on)
    if (darkScheme && KSharedConfig::openConfig(QStringLiteral("kwinrc"))->group(QStringLiteral("org.kde.kdecoration2")).readEntry("theme", QString()).endsWith(QLatin1String("Light"), Qt::CaseInsensitive)) {
        s_ngAuroraBodyOpacity = qBound(10, s_ngAuroraBodyOpacity - 22, 100);
    }
}

int ngTextShadowMode()
{
    if (s_ngTextShadow < 0) {
        ngReadTextShadow(KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Common")));
    }
    return s_ngTextShadow;
}

bool ngTextShadowSetting()
{
    return ngTextShadowMode() != 0;
}

bool ngLowContrastOnGlass(qreal opacity)
{
    // what lies behind the window cannot be seen: the worst case, a white window behind light text (a black one behind
    // dark text) through the glass's colour at its opacity, against 4.5:1 (as Breeze NG reckons it)
    const QPalette palette = QGuiApplication::palette();
    const QColor text = palette.color(QPalette::WindowText), sheet = palette.color(QPalette::Window);
    auto luminance = [](const QColor &c) {
        auto linear = [](qreal v) {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
    };
    const qreal alpha = qBound(0.0, opacity, 1.0);
    const qreal behind = text.lightnessF() > 0.5 ? 1.0 : 0.0;
    const QColor ground = QColor::fromRgbF(alpha * sheet.redF() + (1 - alpha) * behind, alpha * sheet.greenF() + (1 - alpha) * behind,
                                           alpha * sheet.blueF() + (1 - alpha) * behind);
    const qreal a = luminance(text), b = luminance(ground);
    return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05) < 4.5;
}

bool ngTextHalo()
{
    if (!ngAurora() || qApp->property("_breeze_ng_bare_glass").toBool()) {
        return false;
    }
    const int mode = ngTextShadowMode();
    return mode == 2 || (mode == 1 && ngLowContrastOnGlass(s_ngAuroraBodyOpacity / 100.0));
}

QColor ngHaloInk(const QColor &ink, const QPalette &palette)
{
    if (ink.alphaF() > 0.98 || !ngTextHalo()) {
        return ink;
    }
    const QColor ground = palette.color(QPalette::Active, QPalette::Window);
    // (nearly the tone of the main text: on glass over a white window a mid grey had no contrast left; the smaller type
    // of the details and captions keeps them apart from the names)
    const qreal a = qMax(ink.alphaF(), 0.9);
    return QColor::fromRgbF(a * ink.redF() + (1 - a) * ground.redF(), a * ink.greenF() + (1 - a) * ground.greenF(), a * ink.blueF() + (1 - a) * ground.blueF());
}

void ngPaintTextHalo(QPainter *painter, const QColor &textColour, const std::function<void(const QPointF &)> &draw, qreal strength)
{
    // as Breeze NG draws it under the text of its controls: a shadow of the opposite tone, mostly below the strokes and
    // a little at their sides (a ring all round blurred small grey text instead of setting it off; see
    // Style::drawItemText there)
    static const struct {
        qreal dx, dy, alpha;
    } spots[] = {{0, 1, 0.55}, {-1, 1, 0.22}, {1, 1, 0.22}, {0, 2, 0.22}, {-1, 0, 0.12}, {1, 0, 0.12}};
    const QColor base = textColour.lightnessF() > 0.5 ? QColor(0, 0, 0) : QColor(255, 255, 255);
    const qreal faint = textColour.alphaF() * strength; // (lighter under the small grey details than under a name)
    painter->save();
    for (const auto &spot : spots) {
        QColor c = base;
        c.setAlphaF(spot.alpha * faint);
        painter->setPen(c);
        draw(QPointF(spot.dx, spot.dy));
    }
    painter->restore();
}

bool ngSidebarHalo()
{
    return qApp->property("_ng_sidebar_halo").toBool();
}

void ngPaintShapeHalo(QPainter *painter, const QImage &shape, const QPointF &topLeft, const QColor &textColour, qreal strength, bool keep)
{
    if (shape.isNull()) {
        return;
    }
    // the shape in the opposite tone, then laid as the text's shadow is (mostly below, a little at the sides); kept for
    // the shapes drawn again and again (the same row, the same icon)
    static QCache<qint64, QImage> tinted(300);
    const QColor tone = textColour.lightnessF() > 0.5 ? QColor(0, 0, 0) : QColor(255, 255, 255);
    const qint64 key = shape.cacheKey() ^ (qint64(tone.rgba()) << 1);
    QImage fresh;
    QImage *dark = keep ? tinted.object(key) : nullptr;
    if (!dark) {
        // (a shape painted for this one time, a row: not kept)
        fresh = shape.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter tint(&fresh);
        tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tint.fillRect(fresh.rect(), tone);
        tint.end();
        fresh.setDevicePixelRatio(shape.devicePixelRatio());
        if (keep) {
            dark = new QImage(fresh);
            tinted.insert(key, dark);
        } else {
            dark = &fresh;
        }
    }
    static const struct {
        qreal dx, dy, alpha;
    } spots[] = {{0, 1, 0.55}, {-1, 1, 0.22}, {1, 1, 0.22}, {0, 2, 0.22}, {-1, 0, 0.12}, {1, 0, 0.12}};
    const qreal opacity = painter->opacity();
    for (const auto &spot : spots) {
        painter->setOpacity(opacity * spot.alpha * strength * textColour.alphaF());
        painter->drawImage(topLeft + QPointF(spot.dx, spot.dy), *dark);
    }
    painter->setOpacity(opacity);
}

void ngLoadAuroraSettings()
{
    auto config = KSharedConfig::openConfig(QStringLiteral("breezengrc"));
    config->reparseConfiguration();
    const KConfigGroup common = config->group(QStringLiteral("Common"));
    ngReadTextShadow(common);
    s_ngAuroraPanel = qBound(0, common.readEntry("AuroraPanelVeil", 5), 40);
    s_ngAuroraButton = qBound(0, common.readEntry("AuroraButtonVeil", 7), 40);
    s_ngAuroraFull = common.readEntry("AuroraFullSelection", false);
    s_ngAccentTint = common.readEntry("AccentTint", true);
}

qreal ngAuroraVeilAlpha(bool dark, bool button)
{
    return (button ? s_ngAuroraButton : s_ngAuroraPanel) / 100.0 * (dark ? 1.0 : 0.75);
}

QColor ngAuroraFrost(bool button)
{
    // white with a tinge of the accent, as Breeze NG's frost: the panels of a light scheme 12 %, the fields, pills and
    // buttons on them 15 % (the panels have the glass darkening them). A grey accent: white
    const QColor accent = QGuiApplication::palette().color(QPalette::Active, QPalette::Highlight);
    if (accent.hslSaturationF() < 0.15 || !s_ngAccentTint) {
        return QColor(255, 255, 255);
    }
    const qreal t = button ? 0.15 : 0.12;
    return QColor::fromRgbF(1.0 - t + t * accent.redF(), 1.0 - t + t * accent.greenF(), 1.0 - t + t * accent.blueF());
}

QColor ngAuroraTinted(const QColor &colour, qreal amount)
{
    // (Aurora on a light scheme only: elsewhere the colour as it is)
    const QColor accent = QGuiApplication::palette().color(QPalette::Active, QPalette::Highlight);
    if (!ngAurora() || ngIsDark(QGuiApplication::palette()) || accent.hslSaturationF() < 0.15 || !s_ngAccentTint) {
        return colour;
    }
    QColor out = QColor::fromRgbF(colour.redF() * (1 - amount) + accent.redF() * amount, colour.greenF() * (1 - amount) + accent.greenF() * amount,
                                  colour.blueF() * (1 - amount) + accent.blueF() * amount);
    out.setAlphaF(colour.alphaF());
    return out;
}

QString ngAuroraFrostRgb()
{
    const QColor frost = ngAuroraFrost(true); // (style sheets colour fields, pills and buttons)
    return QStringLiteral("%1, %2, %3").arg(frost.red()).arg(frost.green()).arg(frost.blue());
}

QColor ngAuroraVeil(bool dark, bool button)
{
    // light schemes: frost, white and denser (black ink on light glass read as grey): as Helper::auroraVeilColor in
    // Breeze NG. (Tinged by the accent: ngAuroraFrost)
    QColor ink = dark ? QColor(255, 255, 255) : ngAuroraFrost(button);
    ink.setAlphaF(dark ? ngAuroraVeilAlpha(dark, button) : qMin(ngAuroraVeilAlpha(dark, button) * (button ? 10.5 : 8.8), 0.92));
    return ink;
}

bool ngAuroraFull()
{
    return s_ngAuroraFull;
}

QColor ngAuroraSelection(const QPalette &palette, qreal more)
{
    // (the application's scheme: a panel may blank its own window colour)
    const bool dark = QGuiApplication::palette().color(QPalette::Window).lightnessF() < 0.5;
    if (s_ngAuroraFull) {
        const QColor accent = ngAuroraAccent(palette, 1.0);
        float h, s, l;
        accent.getHslF(&h, &s, &l);
        return QColor::fromHslF(h, s, qBound(0.0, (dark ? 0.54 : 0.52) + more * 0.5, 1.0));
    }
    return ngAuroraAccent(palette, qMin(1.0, (dark ? 0.34 : 0.22) + more));
}

bool ngWidgetStyleIsNg()
{
    return QApplication::style()->name().compare(QLatin1String("breezeng"), Qt::CaseInsensitive) == 0;
}

void ngPaintWindowGradient(QPainter *painter, const QRectF &windowRect, const QPalette &palette)
{
    // the tone of the glass sidebar's card on the window colour: lighter at the top, the window colour at the foot
    const QColor window = palette.color(QPalette::Active, QPalette::Window);
    const bool dark = ngIsDark(palette);
    const QColor top = dark ? window.lighter(118) : QColor::fromRgbF(window.redF() * 0.55 + 0.45, window.greenF() * 0.55 + 0.45, window.blueF() * 0.55 + 0.45);
    const QColor bottom = dark ? window.lighter(104) : window.darker(102);
    QLinearGradient gradient(windowRect.topLeft(), windowRect.bottomLeft());
    gradient.setColorAt(0.0, top);
    gradient.setColorAt(1.0, bottom);
    painter->fillRect(windowRect, gradient);
}

QColor ngSelectionText(const QPalette &palette)
{
    const QColor fill = palette.color(QPalette::Active, QPalette::Highlight);
    const QColor text = palette.color(QPalette::Active, QPalette::HighlightedText);
    auto luminance = [](const QColor &c) {
        auto linear = [](qreal v) {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
    };
    auto contrast = [&](const QColor &c) {
        const qreal a = luminance(fill), b = luminance(c);
        return (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
    };
    // the scheme's own colour when it reads well; otherwise whichever reads better of it and white (or near black on a
    // pale accent). A plain 2:1 floor kept the dark slate that Breeze NG's light Glass gives the highlighted text: dark
    // on the blue, 2.3:1, where white gives 4:1. (Breeze: white on its blue, 2.5:1, which white still wins)
    if (contrast(text) >= 4.5) {
        return text;
    }
    const QColor other = ngOnAccent(fill);
    return contrast(other) > contrast(text) ? other : text;
}

QColor ngOnAccent(const QColor &fill)
{
    // relative luminance (sRGB weights, without the gamma: close enough to tell light from dark)
    const qreal luminance = 0.2126 * fill.redF() + 0.7152 * fill.greenF() + 0.0722 * fill.blueF();
    if (luminance <= 0.58) {
        return QColor(255, 255, 255);
    }
    // on a pale accent: near black leaning to the accent's hue, as the text of Breeze NG (a plain black stood apart)
    if (fill.hslSaturationF() < 0.15) {
        return QColor(20, 22, 26);
    }
    return QColor::fromHslF(fill.hslHueF(), qMin(0.55, fill.hslSaturationF()), 0.17);
}

QColor ngAuroraSelectionText(const QPalette &palette)
{
    if (s_ngAuroraFull) {
        return QColor(255, 255, 255);
    }
    if (QGuiApplication::palette().color(QPalette::Window).lightnessF() >= 0.5) {
        float h, s, l;
        ngAuroraAccent(palette, 1.0).getHslF(&h, &s, &l);
        return QColor::fromHslF(h, s, 0.38); // on a light sheet of the accent: the accent itself, deep enough to read
    }
    return palette.color(QPalette::WindowText);
}

QColor ngAuroraAccent(const QPalette &palette, qreal alpha)
{
    const QColor highlight = QGuiApplication::palette().color(QPalette::Active, QPalette::Highlight); // the application's: panels blank their own
    const qreal hue = highlight.hslHueF() < 0 ? 0.58 : highlight.hslHueF();
    const qreal saturation = (highlight.hslSaturationF() < 0.15 ? highlight.hslSaturationF() : qBound(0.55, highlight.hslSaturationF() * 1.3, 0.90));
    QColor accent = QColor::fromHslF(hue, saturation, palette.color(QPalette::Window).lightnessF() < 0.5 ? 0.66 : 0.52);
    accent.setAlphaF(alpha);
    return accent;
}

bool ngTiles()
{
    const bool off = ngSetting("TILES").toLower() == QLatin1String("off");
    return !off;
}

bool ngIsDark(const QPalette &palette)
{
    return palette.color(QPalette::Window).lightnessF() < 0.5;
}

QColor ngAccent(const QColor &colour, bool dark)
{
    float h, s, l;
    colour.getHslF(&h, &s, &l);
    return QColor::fromHslF(h < 0 ? 0 : h, (dark || s < 0.15f) ? s : qMin(1.0f, s * 1.15f + 0.05f), dark ? qMax(l, 0.64f) : qMin(l, 0.40f)); // (a grey stays grey)
}

bool ngNoIcons()
{
    const bool show = ngSetting("ICONS").toLower() == QLatin1String("show");
    return !show && ngTwoLineList();
}

bool ngPlainItem(const QGraphicsItem *item)
{
    for (const QGraphicsItem *it = item; it; it = it->parentItem()) {
        if (const QGraphicsObject *object = it->toGraphicsObject(); object && object->property("_ng_plain").toBool()) {
            return true;
        }
    }
    return false;
}

bool ngTwoLineList(const QGraphicsItem *item)
{
    return !ngPlainItem(item) && ngTwoLineList();
}

bool ngNoIcons(const QGraphicsItem *item)
{
    return !ngPlainItem(item) && ngNoIcons();
}

bool ngRowColumns()
{
    // (with every mark of the rows: the drawing of the file, the tile, the pill, the signs...)
    return ngSetting("ROW_COLUMNS").toLower() == QLatin1String("on") && ngNoIcons();
}

bool ngRowColumns(const QGraphicsItem *item)
{
    if (!ngNoIcons()) {
        return false;
    }
    for (const QGraphicsItem *it = item; it; it = it->parentItem()) {
        if (const QGraphicsObject *object = it->toGraphicsObject()) {
            const QVariant own = object->property("_ng_row_columns");
            if (own.isValid()) {
                return own.toBool();
            }
        }
    }
    return ngRowColumns();
}

// dolphin-ng: the rows drawn without Dolphin's icon (two lines, Details with columns) had one height whatever the
// zoom, so zooming changed nothing one could see. What the zoom adds over the mode's default size (16 px icons, 48 px
// previews: there the row is as it always was) is added to the row; the tile, the drawing and the icon follow it
int ngRowZoomRoom(const KItemListView *view)
{
    if (!view) {
        return 0;
    }
    const auto *files = qobject_cast<const KFileItemListView *>(view);
    const int base = files && files->previewsShown() ? 48 : 22;
    return qBound(0, view->styleOption().iconSize - base, 96);
}

bool ngDetailsPlain()
{
    return ngSetting("DETAILS_LOOK").toLower() != QLatin1String("tiles");
}

bool ngDetailsCompact()
{
    return ngSetting("DETAILS_DENSITY").toLower() == QLatin1String("compact");
}

void KItemListWidget::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    // dolphin-ng: painted into the item's kept picture (the cache mode set in the constructor) there is no widget: the
    // view's own viewport stands for it (its palette, its focus)
    if (!widget && scene() && !scene()->views().isEmpty()) {
        widget = scene()->views().constFirst()->viewport();
    }
    Q_UNUSED(option)

    // dolphin-ng: with any style but "stripe" the view sets m_alternateBackground on every row
    // (see KItemListView::updateAlternateBackgroundForWidget) and the row is drawn here.
    if (m_alternateBackground && ngRowStyle() == NgRowStyle::Card && !(ngRowColumns(this) && ngDetailsPlain())) { // (the plain Details view: no card)
        // a rounded card per row, darker than the view, with a hairline of light along its top edge;
        // same footprint as the hover/selection shape of the style
        const QRectF card = selectionRectFull().adjusted(3, 3, -3, -3);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(Qt::NoPen);
        const bool dark = ngIsDark(m_styleOption.palette);
        if (ngAurora()) {
            // Breeze NG Aurora: a light veil on the window's glass, no lit edge (half as dense in the Details view on a
            // dark scheme: its columns of light text are read on it)
            QColor veil = ngAuroraVeil(dark);
            if (dark && ngRowColumns(this)) {
                veil.setAlphaF(veil.alphaF() * 0.5);
            }
            painter->setBrush(veil);
            if (!dark) {
                painter->setPen(QPen(QColor(255, 255, 255, 140), 1)); // frost has a bright hairline edge
                painter->drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
                painter->setPen(Qt::NoPen);
            } else {
                painter->drawRoundedRect(card, 8, 8);
            }
        } else {
            painter->setBrush(dark ? QColor(0, 0, 0, 66) : QColor(0, 0, 0, 14)); // darker than the view on either scheme
            painter->drawRoundedRect(card, 5, 5);
            painter->setPen(QPen(dark ? QColor(255, 255, 255, 11) : QColor(255, 255, 255, 170), 1));
            painter->drawLine(QPointF(card.left() + 5, card.top() + 0.5), QPointF(card.right() - 5, card.top() + 0.5));
        }
        painter->restore();
    } else if (m_alternateBackground && ngRowStyle() == NgRowStyle::Open) {
        // open rows: no card and no separator; the row is told apart by its colour wash alone
    } else if (m_alternateBackground && ngRowStyle() == NgRowStyle::Line) {
        // a hairline under the row that fades out towards both ends
        QColor lineColor = m_styleOption.palette.color(QPalette::Text);
        QColor transparent = lineColor;
        lineColor.setAlphaF(0.10);
        transparent.setAlphaF(0.0);
        QLinearGradient gradient(0, 0, size().width(), 0);
        gradient.setColorAt(0.0, transparent);
        gradient.setColorAt(0.12, lineColor);
        gradient.setColorAt(0.88, lineColor);
        gradient.setColorAt(1.0, transparent);
        painter->fillRect(QRectF(0, size().height() - 1, size().width(), 1), gradient);
    } else if (m_alternateBackground && ngRowStyle() == NgRowStyle::Stripe) {
        QColor backgroundColor = m_styleOption.palette.color(QPalette::AlternateBase);
        if (!widget->hasFocus()) {
            QColor baseColor = m_styleOption.palette.color(QPalette::Base);
            if (baseColor.lightnessF() > 0.5) {
                // theme seems light
                backgroundColor = backgroundColor.lighter(101);
            } else {
                // theme seems dark
                backgroundColor = backgroundColor.darker(101);
            }
        }

        const QRectF backgroundRect(0, 0, size().width(), size().height());
        painter->fillRect(backgroundRect, backgroundColor);
    }

    const QStyle::State selectedState(m_selected ? QStyle::State_Selected : QStyle::State(0));
    if ((m_selected || m_current || (ngRingSelection() && m_ngSelProgress > 0.001)) && m_editedRole.isEmpty()) {
        const QStyle::State activeState(isActiveWindow() && widget->hasFocus() ? QStyle::State_Active : 0);
        // Only pass State_Selected when the item is actually selected, not just when
        // it has keyboard focus (m_current), to avoid styles drawing a persistent
        // selection highlight on focused but unselected items.
        drawItemStyleOption(painter, widget, activeState | selectedState | QStyle::State_Enabled | QStyle::State_Item);
    }

    if (m_hoverOpacity > 0.0 && ngNoHover()) {
        // nothing: no hover look on this item now
    } else if (m_hoverOpacity > 0.0 && ngRingSelection()) {
        // the ring is drawn around the item, outside its rect: straight onto the painter, not into the cache
        const QStyle::State activeState(isActiveWindow() && widget->hasFocus() ? QStyle::State_Active | QStyle::State_Enabled : 0);
        const qreal opacity = painter->opacity();
        painter->setOpacity(m_hoverOpacity * opacity);
        drawItemStyleOption(painter, widget, activeState | selectedState | QStyle::State_MouseOver | QStyle::State_Item);
        painter->setOpacity(opacity);
    } else if (m_hoverOpacity > 0.0) {
        if (!m_hoverCache) {
            // Initialize the m_hoverCache pixmap to improve the drawing performance
            // when fading the hover background
            m_hoverCache = new QPixmap(size().toSize());
            m_hoverCache->fill(Qt::transparent);

            QPainter pixmapPainter(m_hoverCache);
            const QStyle::State activeState(isActiveWindow() && widget->hasFocus() ? QStyle::State_Active | QStyle::State_Enabled : 0);
            drawItemStyleOption(&pixmapPainter, widget, activeState | selectedState | QStyle::State_MouseOver | QStyle::State_Item);
        }

        const qreal opacity = painter->opacity();
        painter->setOpacity(m_hoverOpacity * opacity);
        painter->drawPixmap(0, 0, *m_hoverCache);
        painter->setOpacity(opacity);
    }
}

void KItemListWidget::setVisibleRoles(const QList<QByteArray> &roles)
{
    const QList<QByteArray> previousRoles = m_visibleRoles;
    m_visibleRoles = roles;

    visibleRolesChanged(roles, previousRoles);
    update();
}

QList<QByteArray> KItemListWidget::visibleRoles() const
{
    return m_visibleRoles;
}

void KItemListWidget::setColumnWidth(const QByteArray &role, qreal width)
{
    const qreal previousWidth = m_columnWidths.value(role);
    if (previousWidth != width) {
        m_columnWidths.insert(role, width);
        columnWidthChanged(role, width, previousWidth);
        update();
    }
}

qreal KItemListWidget::columnWidth(const QByteArray &role) const
{
    return m_columnWidths.value(role);
}

void KItemListWidget::setSidePadding(qreal leftPaddingWidth, qreal rightPaddingWidth)
{
    bool changed = false;
    if (m_leftPadding != leftPaddingWidth) {
        m_leftPadding = leftPaddingWidth;
        changed = true;
    }

    if (m_rightPadding != rightPaddingWidth) {
        m_rightPadding = rightPaddingWidth;
        changed = true;
    }

    if (!changed) {
        return;
    }

    sidePaddingChanged(leftPaddingWidth, rightPaddingWidth);
    update();
}

qreal KItemListWidget::leftPadding() const
{
    return m_leftPadding;
}

qreal KItemListWidget::rightPadding() const
{
    return m_rightPadding;
}

void KItemListWidget::setStyleOption(const KItemListStyleOption &option)
{
    if (m_styleOption == option) {
        return;
    }

    const KItemListStyleOption previous = m_styleOption;
    clearHoverCache();
    m_styleOption = option;
    styleOptionChanged(option, previous);
    update();
}

const KItemListStyleOption &KItemListWidget::styleOption() const
{
    return m_styleOption;
}

void KItemListWidget::setSelected(bool selected)
{
    if (m_selected != selected) {
        m_selected = selected;
        if (m_selectionToggle) {
            m_selectionToggle->setChecked(selected);
        }
        selectedChanged(selected);
        clearHoverCache();
        update();
        if (ngRingSelection()) {
            // the ring comes out from under the card (or goes back under it), the bridges to its neighbours with it
            if (!m_ngSelAnim) {
                m_ngSelAnim = new QVariantAnimation(this);
                m_ngSelAnim->setDuration(170);
                m_ngSelAnim->setEasingCurve(QEasingCurve::OutCubic);
                connect(m_ngSelAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
                    m_ngSelProgress = value.toReal();
                    update();
                    if (parentItem()) {
                        const auto siblings = parentItem()->childItems();
                        for (QGraphicsItem *item : siblings) {
                            if (item != this && item->isVisible()) {
                                item->update();
                            }
                        }
                    }
                });
            }
            m_ngSelAnim->stop();
            m_ngSelAnim->setStartValue(m_ngSelProgress);
            m_ngSelAnim->setEndValue(selected ? 1.0 : 0.0);
            m_ngSelAnim->start();
        } else {
            m_ngSelProgress = selected ? 1.0 : 0.0;
        }
        if (ngRingSelection() && parentItem()) {
            // dolphin-ng: selected cards next to each other share one outline: the others redraw their part of it
            const auto siblings = parentItem()->childItems();
            for (QGraphicsItem *item : siblings) {
                if (item != this && item->isVisible()) {
                    item->update();
                }
            }
        }
    }
}

bool KItemListWidget::isSelected() const
{
    return m_selected;
}

void KItemListWidget::setCurrent(bool current)
{
    if (m_current != current) {
        m_current = current;
        currentChanged(current);
        update();
    }
}

bool KItemListWidget::isCurrent() const
{
    return m_current;
}

void KItemListWidget::setHovered(bool hovered)
{
    if (hovered == m_hovered) {
        return;
    }

    m_hovered = hovered;

    m_hoverSequenceIndex = 0;

    if (hovered) {
        setHoverOpacity(1.0);

        // dolphin-ng: a widget without a place for the toggle (the cards) gets none
        // dolphin-ng: not over the drawn rows of the list and the Details view (a "+" at the start of the row, over the
        // icon or the tree, said nothing a click on the row does not do)
        const auto *standardView = qobject_cast<const KStandardItemListView *>(parentWidget());
        const bool ngRows = standardView && standardView->itemLayout() == KStandardItemListView::DetailsLayout && ngNoIcons(this);
        if (m_enabledSelectionToggle && !ngRows && !(QApplication::mouseButtons() & Qt::LeftButton) && !selectionToggleRect().isEmpty()) {
            initializeSelectionToggle();
        }

        hoverSequenceStarted();

        const KConfigGroup globalConfig(KSharedConfig::openConfig(), QStringLiteral("PreviewSettings"));
        const int interval = globalConfig.readEntry("HoverSequenceInterval", 700);

        m_hoverSequenceTimer.start(interval);
    } else {
        setHoverOpacity(0.0);

        if (m_selectionToggle) {
            m_selectionToggle->deleteLater();
            m_selectionToggle = nullptr;
        }

        hoverSequenceEnded();
        m_hoverSequenceTimer.stop();
    }

    hoveredChanged(hovered);
    update();
}

bool KItemListWidget::isHovered() const
{
    return m_hovered;
}

void KItemListWidget::setExpansionAreaHovered(bool hovered)
{
    if (hovered == m_expansionAreaHovered) {
        return;
    }
    m_expansionAreaHovered = hovered;
    update();
}

bool KItemListWidget::expansionAreaHovered() const
{
    return m_expansionAreaHovered;
}

void KItemListWidget::setHoverPosition(const QPointF &pos)
{
    if (m_selectionToggle) {
        m_selectionToggle->setHovered(selectionToggleRect().contains(pos));
    }
}

void KItemListWidget::setAlternateBackground(bool enable)
{
    if (m_alternateBackground != enable) {
        m_alternateBackground = enable;
        alternateBackgroundChanged(enable);
        update();
    }
}

bool KItemListWidget::alternateBackground() const
{
    return m_alternateBackground;
}

void KItemListWidget::setEnabledSelectionToggle(bool enable)
{
    if (m_enabledSelectionToggle != enable) {
        m_enabledSelectionToggle = enable;

        // We want the change to take effect immediately.
        if (m_enabledSelectionToggle) {
            if (m_hovered) {
                initializeSelectionToggle();
            }
        } else if (m_selectionToggle) {
            m_selectionToggle->deleteLater();
            m_selectionToggle = nullptr;
        }

        update();
    }
}

bool KItemListWidget::enabledSelectionToggle() const
{
    return m_enabledSelectionToggle;
}

void KItemListWidget::setSiblingsInformation(const QBitArray &siblings)
{
    const QBitArray previous = m_siblingsInfo;
    m_siblingsInfo = siblings;
    siblingsInformationChanged(m_siblingsInfo, previous);
    update();
}

QBitArray KItemListWidget::siblingsInformation() const
{
    return m_siblingsInfo;
}

void KItemListWidget::setEditedRole(const QByteArray &role)
{
    if (m_editedRole != role) {
        const QByteArray previous = m_editedRole;
        m_editedRole = role;
        editedRoleChanged(role, previous);
    }
}

QByteArray KItemListWidget::editedRole() const
{
    return m_editedRole;
}

void KItemListWidget::setIconSize(int iconSize)
{
    if (m_iconSize != iconSize) {
        const int previousIconSize = m_iconSize;
        m_iconSize = iconSize;
        iconSizeChanged(iconSize, previousIconSize);
    }
}

int KItemListWidget::iconSize() const
{
    return m_iconSize;
}

bool KItemListWidget::contains(const QPointF &point) const
{
    if (!QGraphicsWidget::contains(point)) {
        return false;
    }

    return selectionRectFull().contains(point) || expansionToggleRect().contains(point);
}

QRectF KItemListWidget::textFocusRect() const
{
    return textRect();
}

QRectF KItemListWidget::selectionToggleRect() const
{
    return QRectF();
}

QRectF KItemListWidget::expansionToggleRect() const
{
    return QRectF();
}

QPixmap KItemListWidget::createDragPixmap(const QStyleOptionGraphicsItem *option, QWidget *widget)
{
    QPixmap pixmap(size().toSize() * widget->devicePixelRatio());
    pixmap.setDevicePixelRatio(widget->devicePixelRatio());
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);

    const bool oldAlternateBackground = m_alternateBackground;
    const bool wasSelected = m_selected;
    const bool wasHovered = m_hovered;

    setAlternateBackground(false);
    setHovered(false);

    paint(&painter, option, widget);

    setAlternateBackground(oldAlternateBackground);
    setSelected(wasSelected);
    setHovered(wasHovered);

    return pixmap;
}

void KItemListWidget::startActivateSoonAnimation(int timeUntilActivation)
{
    Q_UNUSED(timeUntilActivation)
}

void KItemListWidget::dataChanged(const QHash<QByteArray, QVariant> &current, const QSet<QByteArray> &roles)
{
    Q_UNUSED(current)
    Q_UNUSED(roles)
}

void KItemListWidget::visibleRolesChanged(const QList<QByteArray> &current, const QList<QByteArray> &previous)
{
    Q_UNUSED(current)
    Q_UNUSED(previous)
}

void KItemListWidget::columnWidthChanged(const QByteArray &role, qreal current, qreal previous)
{
    Q_UNUSED(role)
    Q_UNUSED(current)
    Q_UNUSED(previous)
}

void KItemListWidget::sidePaddingChanged(qreal leftPaddingWidth, qreal rightPaddingWidth)
{
    Q_UNUSED(leftPaddingWidth)
    Q_UNUSED(rightPaddingWidth)
}

void KItemListWidget::styleOptionChanged(const KItemListStyleOption &current, const KItemListStyleOption &previous)
{
    Q_UNUSED(previous)

    // set the initial value of m_iconSize if not set
    if (m_iconSize == -1) {
        m_iconSize = current.iconSize;
    }
}

void KItemListWidget::currentChanged(bool current)
{
    Q_UNUSED(current)
}

void KItemListWidget::selectedChanged(bool selected)
{
    Q_UNUSED(selected)
}

void KItemListWidget::hoveredChanged(bool hovered)
{
    Q_UNUSED(hovered)
}

void KItemListWidget::pressedChanged(bool pressed)
{
    Q_UNUSED(pressed)
}

void KItemListWidget::alternateBackgroundChanged(bool enabled)
{
    Q_UNUSED(enabled)
}

void KItemListWidget::siblingsInformationChanged(const QBitArray &current, const QBitArray &previous)
{
    Q_UNUSED(current)
    Q_UNUSED(previous)
}

void KItemListWidget::editedRoleChanged(const QByteArray &current, const QByteArray &previous)
{
    Q_UNUSED(current)
    Q_UNUSED(previous)
}

void KItemListWidget::iconSizeChanged(int current, int previous)
{
    Q_UNUSED(current)
    Q_UNUSED(previous)
}

void KItemListWidget::resizeEvent(QGraphicsSceneResizeEvent *event)
{
    QGraphicsWidget::resizeEvent(event);
    clearHoverCache();

    if (m_selectionToggle) {
        const QRectF &toggleRect = selectionToggleRect();
        m_selectionToggle->setPos(toggleRect.topLeft());
        m_selectionToggle->resize(toggleRect.size());
    }
}

void KItemListWidget::hoverSequenceStarted()
{
}

void KItemListWidget::hoverSequenceIndexChanged(int sequenceIndex)
{
    Q_UNUSED(sequenceIndex);
}

void KItemListWidget::hoverSequenceEnded()
{
}

qreal KItemListWidget::hoverOpacity() const
{
    return m_hoverOpacity;
}

int KItemListWidget::hoverSequenceIndex() const
{
    return m_hoverSequenceIndex;
}

void KItemListWidget::slotHoverSequenceTimerTimeout()
{
    m_hoverSequenceIndex++;
    hoverSequenceIndexChanged(m_hoverSequenceIndex);
}

void KItemListWidget::initializeSelectionToggle()
{
    Q_ASSERT(m_enabledSelectionToggle);

    if (!m_selectionToggle) {
        m_selectionToggle = new KItemListSelectionToggle(this);
    }

    const QRectF toggleRect = selectionToggleRect();
    m_selectionToggle->setPos(toggleRect.topLeft());
    m_selectionToggle->resize(toggleRect.size());

    m_selectionToggle->setChecked(isSelected());
}

void KItemListWidget::setHoverOpacity(qreal opacity)
{
    m_hoverOpacity = opacity;
    if (m_selectionToggle) {
        m_selectionToggle->setOpacity(opacity);
    }

    if (m_hoverOpacity <= 0.0) {
        delete m_hoverCache;
        m_hoverCache = nullptr;
    }

    update();
}

void KItemListWidget::clearHoverCache()
{
    delete m_hoverCache;
    m_hoverCache = nullptr;
}

bool KItemListWidget::isPressed() const
{
    return m_clickHighlighted;
}

void KItemListWidget::setPressed(bool enabled)
{
    if (m_clickHighlighted != enabled) {
        m_clickHighlighted = enabled;
        clearHoverCache();
        pressedChanged(enabled);
        update();
    }
}

bool KItemListWidget::ngRingSelection() const
{
    return false;
}

bool KItemListWidget::ngNoHover() const
{
    return false;
}

// dolphin-ng: the outline of the block of selected cards this one belongs to (cards next to each other, side by
// side or one above the other), in this item's coordinates. Every card of the block computes the same outline and
// draws the part of it inside its own reach (its rect and half of the gaps around it), so the pieces join.
static QPainterPath ngRoundedOutline(const QPainterPath &area, qreal radius)
{
    QPainterPath rounded;
    const QList<QPolygonF> polygons = area.toSubpathPolygons();
    for (QPolygonF polygon : polygons) {
        if (polygon.size() > 1 && polygon.first() == polygon.last()) {
            polygon.removeLast();
        }
        // drop the points in the middle of a straight run
        QPolygonF corners;
        for (int i = 0; i < polygon.size(); ++i) {
            const QPointF a = polygon.at((i + polygon.size() - 1) % polygon.size()), p = polygon.at(i), b = polygon.at((i + 1) % polygon.size());
            const bool straight = (qAbs(a.x() - p.x()) < 0.01 && qAbs(p.x() - b.x()) < 0.01) || (qAbs(a.y() - p.y()) < 0.01 && qAbs(p.y() - b.y()) < 0.01);
            if (!straight) {
                corners.append(p);
            }
        }
        const int n = corners.size();
        if (n < 3) {
            continue;
        }
        // which way the outline turns: the outer (convex) corners get the full radius, the inner (concave) ones
        // a small one, so their curve stays out of the gaps that no card of the block draws
        qreal area2 = 0;
        for (int i = 0; i < n; ++i) {
            const QPointF p = corners.at(i), q = corners.at((i + 1) % n);
            area2 += p.x() * q.y() - q.x() * p.y();
        }
        for (int i = 0; i < n; ++i) {
            const QPointF a = corners.at((i + n - 1) % n), p = corners.at(i), b = corners.at((i + 1) % n);
            const qreal la = QLineF(p, a).length(), lb = QLineF(p, b).length();
            const qreal turn = (p.x() - a.x()) * (b.y() - p.y()) - (p.y() - a.y()) * (b.x() - p.x());
            const bool convex = (turn > 0) == (area2 > 0);
            const qreal r = qMin(convex ? radius : qMin<qreal>(radius, 3.0), qMin(la, lb) / 2.0);
            const QPointF from = p + (a - p) * (r / la), to = p + (b - p) * (r / lb);
            if (i == 0) {
                rounded.moveTo(from);
            } else {
                rounded.lineTo(from);
            }
            rounded.quadTo(p, to);
        }
        rounded.closeSubpath();
    }
    return rounded;
}

QPainterPath KItemListWidget::ngSelectionBlock(qreal grow, QRectF *reach, qreal *alpha) const
{
    const qreal inset = ngBlockInset();
    const QRectF own = QRectF(pos(), size()).adjusted(inset, inset, -inset, -inset);
    QList<QRectF> cards{own};
    QList<qreal> progress{qMax<qreal>(m_ngSelProgress, 0.001)};
    QList<bool> target{isSelected()}; // where each card is going: selected, or on its way out
    if (QGraphicsItem *container = parentItem()) {
        const auto siblings = container->childItems();
        for (QGraphicsItem *item : siblings) {
            auto *other = dynamic_cast<KItemListWidget *>(item);
            if (other && other != this && other->isVisible() && other->ngSelectionProgress() > 0.001) {
                const qreal otherInset = other->ngBlockInset();
                cards.append(QRectF(other->pos(), other->size()).adjusted(otherInset, otherInset, -otherInset, -otherInset));
                progress.append(other->ngSelectionProgress());
                target.append(other->isSelected());
            }
        }
    }
    // neighbours: the next card on the row or in the column. The gap between them grows when the cards fill the row,
    // so it is measured against the card (half of it, 40 px at least), not in pixels alone
    auto beside = [](const QRectF &a, const QRectF &b) { // b just right of a on the same row
        return qAbs(a.top() - b.top()) < 1 && b.left() >= a.right() - 1 && b.left() - a.right() < qMax(40.0, qMin(a.width(), b.width()) * 0.5);
    };
    auto under = [](const QRectF &a, const QRectF &b) { // b just below a in the same column
        return qAbs(a.left() - b.left()) < 1 && b.top() >= a.bottom() - 1 && b.top() - a.bottom() < qMax(40.0, qMin(a.height(), b.height()) * 0.5);
    };
    // Two neighbours share an outline only when both stay selected, or when one leaves (or joins) a card that is
    // already fully selected. A card going out next to one coming in (a click that moves the selection) is not
    // tied to it: each fades on its own, no border slides from one to the other.
    auto linkable = [](bool targetA, qreal progressA, bool targetB, qreal progressB) {
        if (targetA == targetB) {
            return true; // both coming in, or both going out (or both staying): one outline
        }
        return (targetA && progressA >= 0.999) || (targetB && progressB >= 0.999); // leaving (or joining) a settled card
    };
    // the block: the selected cards reachable from this one through neighbours that may be tied
    QList<QRectF> block{own};
    QList<qreal> blockProgress{progress[0]};
    QList<bool> blockTarget{target[0]};
    QList<bool> taken(cards.size(), false);
    taken[0] = true;
    for (int k = 0; k < block.size(); ++k) {
        for (int i = 0; i < cards.size(); ++i) {
            if (!taken[i] && (beside(block[k], cards[i]) || beside(cards[i], block[k]) || under(block[k], cards[i]) || under(cards[i], block[k]))
                && linkable(blockTarget[k], blockProgress[k], target[i], progress[i])) {
                taken[i] = true;
                block.append(cards[i]);
                blockProgress.append(progress[i]);
                blockTarget.append(target[i]);
            }
        }
    }
    // A card on its way in (or out) next to one already selected: the outline of the block wraps it, growing
    // over it from the side they share (shrinking back that way). A card on its own fades in and out instead.
    auto adjacent = [&](int i, int j) {
        return (beside(block[i], block[j]) || beside(block[j], block[i]) || under(block[i], block[j]) || under(block[j], block[i]))
            && linkable(blockTarget[i], blockProgress[i], blockTarget[j], blockProgress[j]);
    };
    auto anchorOf = [&](int i) { // the neighbour furthest along, if it is further along than this card
        int best = -1;
        for (int j = 0; j < block.size(); ++j) {
            if (j != i && blockProgress[j] > blockProgress[i] + 0.001 && adjacent(i, j) && (best < 0 || blockProgress[j] > blockProgress[best])) {
                best = j;
            }
        }
        return best;
    };
    auto grownRect = [&](int i) {
        QRectF full = block[i].adjusted(-grow, -grow, grow, grow);
        const qreal p = blockProgress[i];
        const int a = anchorOf(i);
        if (p >= 0.999 || a < 0) {
            return full;
        }
        const QRectF &n = block[a];
        if (beside(n, block[i])) {
            full.setRight(full.left() + full.width() * p);
        } else if (beside(block[i], n)) {
            full.setLeft(full.right() - full.width() * p);
        } else if (under(n, block[i])) {
            full.setBottom(full.top() + full.height() * p);
        } else {
            full.setTop(full.bottom() - full.height() * p);
        }
        return full;
    };
    QPainterPath area;
    area.setFillRule(Qt::WindingFill);
    qreal strongest = 0;
    for (int i = 0; i < block.size(); ++i) {
        strongest = qMax(strongest, blockProgress[i]);
        const QRectF &a = block[i];
        area.addRect(grownRect(i));
        for (int j = 0; j < block.size(); ++j) {
            const QRectF &b = block[j];
            if ((!beside(a, b) && !under(a, b)) || !linkable(blockTarget[i], blockProgress[i], blockTarget[j], blockProgress[j])) {
                continue;
            }
            // the bridge: whole as soon as one of the two is already there and wraps the other
            const bool wrapping = anchorOf(i) == j || anchorOf(j) == i;
            const qreal p = wrapping ? 1.0 : qMin(blockProgress[i], blockProgress[j]);
            if (p < 0.02) {
                continue;
            }
            // The bridge spans only what both cards have reached: while two cards grow side by side out of the row
            // below, a bridge at full height stood above them, a stray line where the cards meet that vanished when
            // they caught up with it. And only cards that touch the side they share are bridged.
            const QRectF ga = grownRect(i), gb = grownRect(j);
            if (beside(a, b)) {
                const qreal gap = b.left() - a.right();
                const qreal from = qMax(ga.top(), gb.top()), to = qMin(ga.bottom(), gb.bottom());
                if (to - from < 1 || ga.right() < a.right() + grow - 0.5 || gb.left() > b.left() - grow + 0.5) {
                    continue;
                }
                area.addRect(QRectF(a.right() - 1, from, gap + 2, to - from));
                // a 2x2 group: fill the gap where the four meet
                for (int k = 0; k < block.size(); ++k) {
                    if (under(a, block[k])) {
                        for (int l = 0; l < block.size(); ++l) {
                            if (under(b, block[l]) && qMin(blockProgress[k], blockProgress[l]) > 0.98 && qMin(blockProgress[i], blockProgress[j]) > 0.98) {
                                area.addRect(QRectF(a.right(), a.bottom(), gap, block[k].top() - a.bottom()));
                            }
                        }
                    }
                }
            } else {
                const qreal gap = b.top() - a.bottom();
                const qreal from = qMax(ga.left(), gb.left()), to = qMin(ga.right(), gb.right());
                if (to - from < 1 || ga.bottom() < a.bottom() + grow - 0.5 || gb.top() > b.top() - grow + 0.5) {
                    continue;
                }
                area.addRect(QRectF(from, a.bottom() - 1, to - from, gap + 2));
            }
        }
    }
    if (alpha) {
        *alpha = strongest; // a block appearing (or going) all together fades
    }
    if (reach) {
        // this card's part: up to half of the gap towards a neighbour of the block, a little more elsewhere
        qreal left = grow + 3, right = grow + 3, top = grow + 3, bottom = grow + 3;
        for (const QRectF &b : std::as_const(block)) {
            if (beside(own, b)) {
                right = (b.left() - own.right()) / 2.0;
            }
            if (beside(b, own)) {
                left = (own.left() - b.right()) / 2.0;
            }
            if (under(own, b)) {
                bottom = (b.top() - own.bottom()) / 2.0;
            }
            if (under(b, own)) {
                top = (own.top() - b.bottom()) / 2.0;
            }
        }
        *reach = QRectF(inset - left, inset - top, own.width() + left + right, own.height() + top + bottom);
    }
    return ngRoundedOutline(area.simplified(), ngSelectionRadius() + grow).translated(-pos()); // in the item's own coordinates
}

void KItemListWidget::ngPaintCheck(QPainter *painter, QWidget *widget)
{
    // the round check at the top left corner of a selected item with a ring selection, over its content
    // (off unless asked for, setting SELECT_CHECK=show: the ring and the tint say "selected" already)
    if (!ngRingSelection() || m_ngSelProgress < 0.01 || ngSetting("SELECT_CHECK").toLower() != QLatin1String("show")) {
        return;
    }
    const qreal pop = m_ngSelProgress; // the check fades in and out with the ring
    const bool dark = ngIsDark(widget ? widget->palette() : m_styleOption.palette);
    QColor accent = m_styleOption.palette.color(QPalette::Highlight);
    if (dark && accent.lightness() < 150) {
        accent = QColor::fromHsl(accent.hslHue() < 0 ? 210 : accent.hslHue(), qMax(accent.hslSaturation(), 150), 150);
    }
    const QRectF card = selectionRectFull();
    const QPointF centre(card.left() + 10, card.top() + 10);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    // a light wash of the accent over the selected item itself (the veil of the ring lies under its sheet), fading
    // in and out with the ring
    {
        const qreal inset = ngBlockInset() > 0 ? 3 : 0; // rows: their card sits 3 px inside the item
        QColor wash = accent;
        wash.setAlphaF((dark ? 0.13 : 0.10) * pop);
        painter->setPen(Qt::NoPen);
        painter->setBrush(wash);
        painter->drawRoundedRect(card.adjusted(inset, inset, -inset, -inset), ngSelectionRadius(), ngSelectionRadius());
    }
    painter->setPen(QPen(QColor(0, 0, 0, 90), 3));
    painter->setBrush(accent);
    painter->setOpacity(painter->opacity() * pop);
    painter->drawEllipse(centre, 10, 10);
    painter->setPen(QPen(QColor::fromHsl(accent.hslHue() < 0 ? 0 : accent.hslHue(), 60, 22), 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->setBrush(Qt::NoBrush);
    QPainterPath tick;
    tick.moveTo(centre + QPointF(-4.2, 0.2));
    tick.lineTo(centre + QPointF(-1.2, 3.2));
    tick.lineTo(centre + QPointF(4.4, -2.8));
    painter->drawPath(tick);
    painter->restore();
}

bool KItemListWidget::ngOwnSelection() const
{
    return m_alternateBackground && ngTwoLineList(this);
}

qreal KItemListWidget::ngSelectionRadius() const
{
    return 9;
}

void KItemListWidget::drawItemStyleOption(QPainter *painter, QWidget *widget, QStyle::State styleState)
{
    if (ngOwnSelection()) {
        // dolphin-ng: rows and cards draw their own hover and selection, so the look does not depend on the widget
        // style. Hover is a neutral veil; the selection takes the accent colour, with an edge that catches the
        // light at the top left and fades towards the bottom right.
        const bool selected = styleState & QStyle::State_Selected;
        const bool hovered = styleState & QStyle::State_MouseOver;
        if (!selected && !hovered && !(ngRingSelection() && m_ngSelProgress > 0.001)) {
            return; // (a ring still going back under its card is drawn until it is gone)
        }
        const bool dark = ngIsDark(widget ? widget->palette() : m_styleOption.palette);
        const qreal radius = ngSelectionRadius();
        if (ngRingSelection()) {
            // cards: no fill (a tinted ground is what the bubble of files tied together looks like). A ring set off
            // from the card by a small gap, and a round check at its top left corner; hover gives a faint ring
            QColor accent = m_styleOption.palette.color(QPalette::Highlight);
            if (dark && accent.lightness() < 150) {
                accent = QColor::fromHsl(accent.hslHue() < 0 ? 210 : accent.hslHue(), qMax(accent.hslSaturation(), 150), 150);
            }
            const bool aurora = ngAurora();
            if (aurora) {
                accent = ngAuroraAccent(m_styleOption.palette, 1.0);
            }
            const QRectF card = selectionRectFull();
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            QColor ring = accent;
            if (!selected) {
                ring.setAlphaF(0.38);
            } else if (aurora) {
                ring.setAlphaF(0.90);
            }
            // (Breeze NG Aurora: a thinner ring and a stronger tint inside; the ring keeps its small distance from the
            // cards: drawn on their very edges, a block of cards left small rings where four corners meet)
            const qreal width = aurora ? (selected ? 2.0 : 1.5) : selected ? 2.5 : 1.5;
            const qreal gap = 2.5 + width / 2.0;
            if (selected || m_ngSelProgress > 0.001) {
                // one outline around the block of selected cards next to each other, with a faint veil inside
                QRectF reach;
                qreal alpha = 1;
                const QPainterPath block = ngSelectionBlock(gap, &reach, &alpha);
                painter->setClipRect(reach, Qt::IntersectClip);
                QColor veil = accent;
                veil.setAlphaF((aurora ? 0.16 : 0.12) * alpha); // (between the cards of a block: the tint of their sheets)
                ring.setAlphaF(ring.alphaF() * alpha);
                painter->setPen(QPen(ring, width));
                painter->setBrush(veil);
                painter->drawPath(block);
            } else {
                painter->setBrush(Qt::NoBrush);
                painter->setPen(QPen(ring, width));
                painter->drawRoundedRect(card.adjusted(-gap, -gap, gap, gap), radius + gap, radius + gap);
            }
            painter->restore(); // (the check is drawn over the card's content: ngPaintCheck)
            return;
        }
        const QRectF card = radius > 10 ? selectionRectFull() : selectionRectFull().adjusted(3, 3, -3, -3);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (!selected) {
            QLinearGradient veil(card.topLeft(), card.topRight());
            const int base = dark ? 255 : 0;
            veil.setColorAt(0.0, QColor(base, base, base, dark ? 25 : 14));
            veil.setColorAt(1.0, QColor(base, base, base, dark ? 7 : 4));
            painter->setPen(Qt::NoPen);
            painter->setBrush(veil);
            painter->drawRoundedRect(card, radius, radius);
        } else {
            // the accent of the colour scheme, lifted when it is a dark one: as a faint fill it would not show
            QColor accent = m_styleOption.palette.color(QPalette::Highlight);
            if (dark && accent.lightness() < 150) {
                accent = QColor::fromHsl(accent.hslHue() < 0 ? 210 : accent.hslHue(), qMax(accent.hslSaturation(), 150), 150);
            }
            if (ngAurora()) {
                // Breeze NG Aurora: a sheet tinted with the accent and a ring of it on the edge, nothing else
                accent = ngAuroraAccent(m_styleOption.palette, 1.0);
                QColor fill = accent, ring = accent;
                fill.setAlphaF(hovered ? 0.28 : 0.20);
                ring.setAlphaF(0.90);
                painter->setPen(QPen(ring, 2.0));
                painter->setBrush(fill);
                painter->drawRoundedRect(card.adjusted(1, 1, -1, -1), radius, radius);
                painter->restore();
                return;
            }
            QColor fill = accent;
            fill.setAlphaF(hovered ? 0.34 : 0.26);
            painter->setPen(Qt::NoPen);
            painter->setBrush(fill);
            painter->drawRoundedRect(card, radius, radius);
            const QRectF line = card.adjusted(0.6, 0.6, -0.6, -0.6);
            QColor bright = accent.lighter(dark ? 150 : 110), mid = accent, faint = accent;
            bright.setAlphaF(0.95);
            mid.setAlphaF(0.55);
            faint.setAlphaF(0.22);
            QLinearGradient edge(line.topLeft(), QPointF(line.left() + qMin(line.width(), line.height() * 6), line.bottom()));
            edge.setColorAt(0.0, bright);
            edge.setColorAt(0.35, mid);
            edge.setColorAt(1.0, faint);
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(QBrush(edge), 1.2));
            painter->drawRoundedRect(line, radius, radius);
            // a hairline of light just inside the top edge
            painter->setClipRect(QRectF(card.left(), card.top(), card.width(), radius + 2), Qt::IntersectClip);
            painter->setPen(QPen(QColor(255, 255, 255, dark ? 30 : 110), 1));
            painter->drawRoundedRect(card.adjusted(1.6, 1.6, -1.6, -1.6), radius - 1, radius - 1);
        }
        painter->restore();
        return;
    }

    painter->save();
    QStyleOptionViewItem viewItemOption;
    initStyleOption(&viewItemOption);
    viewItemOption.state = styleState;
    viewItemOption.viewItemPosition = QStyleOptionViewItem::OnlyOne;
    viewItemOption.showDecorationSelected = true;
    viewItemOption.rect = selectionRectFull().toRect();
    const bool current = m_current && styleState & QStyle::State_Active;

    // TODO: Remove this check after Plasma 6.8 release
    // See: https://invent.kde.org/plasma/breeze/-/merge_requests/595
    if (style()->name() == QStringLiteral("breeze")) {
        QColor backgroundColor{widget->palette().color(QPalette::Highlight)};
        backgroundColor.setAlphaF(0.0);
        if (m_clickHighlighted) {
            backgroundColor.setAlphaF(1.0);
        } else {
            if (m_selected && m_hovered) {
                backgroundColor.setAlphaF(0.40);
            } else if (m_selected) {
                backgroundColor.setAlphaF(0.32);
            } else if (m_hovered) {
                backgroundColor = widget->palette().color(QPalette::Text);
                backgroundColor.setAlphaF(0.06);
            }
        }
        painter->setRenderHint(QPainter::Antialiasing);
        constexpr int roundness = 5; // From Breeze style.
        constexpr qreal penWidth = 1.25;
        QPainterPath path;
        const qreal adjustment = 0.5 * penWidth; // Use same adjustments as Breeze strokedRect uses, to snap to pixelGrid.
        path.addRoundedRect(selectionRectFull().adjusted(adjustment, adjustment, -adjustment, -adjustment), roundness, roundness);
        painter->fillPath(path, backgroundColor);

        // Focus decoration
        if (current) {
            QColor focusColor{widget->palette().color(QPalette::Highlight)};
            // Set the pen color lighter or darker depending on background color
            focusColor = m_styleOption.palette.color(QPalette::Base).lightnessF() > 0.5 ? focusColor.darker(110) : focusColor.lighter(110);
            focusColor.setAlphaF(m_selected || m_hovered ? 1.0 : 0.8);
            QPen pen{focusColor, penWidth};
            pen.setCosmetic(true);
            painter->strokePath(path, pen);
        }
    } else {
        style()->drawPrimitive(QStyle::PE_PanelItemViewItem, &viewItemOption, painter, widget);

        // Focus decoration (dolphin-ng: not in the two-line list, where it shows as a light line under the row)
        if (current && !(m_alternateBackground && ngTwoLineList(this))) {
            QStyleOptionFocusRect focusRectOption;
            initStyleOption(&focusRectOption);
            focusRectOption.state = QStyle::State_HasFocus;
            if (m_selected && widget->hasFocus()) {
                focusRectOption.state = QStyle::State_HasFocus | QStyle::State_Selected;
            }
            if (m_hovered) {
                 focusRectOption.state |= QStyle::State_MouseOver;
            }
            focusRectOption.rect = viewItemOption.rect;
            style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focusRectOption, painter, widget);
        }
    }
    painter->restore();
}

#include "moc_kitemlistwidget.cpp"
