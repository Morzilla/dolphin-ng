/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "ngrecentview.h"
#include "ngrecentwatch.h"

#include "kitemviews/kitemlistwidget.h"

#include <KFileItem>
#include <KIO/JobUiDelegateFactory>
#include <KIO/ListJob>
#include <KIO/OpenUrlJob>
#include <KIO/PreviewJob>

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QMimeDatabase>
#include <QTimer>
#include <QUrlQuery>
#include <QWheelEvent>

namespace
{
// who did it: ng-recent says it apart from the text, which is in the language of the desktop. (The releases before that
// did not, and wrote the text in English or Italian: it is read out of it)
QString byWhom(const KIO::UDSEntry &entry)
{
    if (entry.contains(KIO::UDSEntry::UDS_EXTRA + 16)) {
        return entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 16);
    }
    static const QRegularExpression who(QStringLiteral(" (?:con|with) (.+)$|, (?:automatico|automatic)(?: \\((.+)\\))?$"));
    const auto match = who.match(entry.stringValue(KIO::UDSEntry::UDS_COMMENT));
    return match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
}

const int s_gap = 6;
const int s_shownChildren = 4; // the files of an operation in sight before "Show all"

QColor hueColor(int hue, bool dark)
{
    switch (hue) {
    case 0:
        return dark ? QColor(0xE6, 0xB2, 0x5C) : QColor(0xA8, 0x6A, 0x12); // new: amber
    case 1:
        return dark ? QColor(0xB9, 0x9C, 0xF0) : QColor(0x7A, 0x4F, 0xC0); // added: violet
    case 2:
        return dark ? QColor(0x86, 0xB6, 0xF2) : QColor(0x2C, 0x6F, 0xC7); // modified: blue
    case 3:
        return dark ? QColor(0x6F, 0xD0, 0x8F) : QColor(0x2A, 0x8A, 0x4A); // downloaded: green
    case 4:
        return dark ? QColor(0xF0, 0x8A, 0x7C) : QColor(0xC0, 0x39, 0x2B); // made by an action: red
    case 7:
        return dark ? QColor(0x6F, 0xD0, 0xD0) : QColor(0x1A, 0x8A, 0x8A); // on its own: teal
    default:
        return dark ? QColor(0xA4, 0xA8, 0xB8) : QColor(0x66, 0x6B, 0x7C);
    }
}

QString homed(QString path)
{
    const QString home = QDir::homePath();
    if (path == home || path.startsWith(home + QLatin1Char('/'))) {
        path.replace(0, home.size(), QLatin1Char('~'));
    }
    return path;
}

QColor faded(QColor colour, qreal alpha)
{
    colour.setAlphaF(alpha);
    return colour;
}

// the sign of an operation: + new files, an arrow files added, a pencil files modified, a turning arrow on its own
void paintSign(QPainter &painter, const QRectF &box, int hue, const QColor &ink)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = box.width() * 0.26;
    painter.setPen(QPen(faded(ink, 0.30), 1));
    painter.setBrush(faded(ink, 0.08));
    painter.drawRoundedRect(box.adjusted(3.5, 0.5, -0.5, -3.5), radius, radius);
    const QRectF front = box.adjusted(0.5, 3.5, -3.5, -0.5);
    painter.setPen(QPen(faded(ink, 0.55), 1));
    painter.setBrush(faded(ink, 0.18));
    painter.drawRoundedRect(front, radius, radius);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(ink, qMax(1.6, box.width() / 18.0), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const QPointF c = front.center();
    const qreal r = front.width() * 0.22;
    if (hue == 0) {
        painter.drawLine(QPointF(c.x() - r, c.y()), QPointF(c.x() + r, c.y()));
        painter.drawLine(QPointF(c.x(), c.y() - r), QPointF(c.x(), c.y() + r));
    } else if (hue == 1) {
        painter.drawLine(QPointF(c.x() - r, c.y()), QPointF(c.x() + r, c.y()));
        painter.drawPolyline(QPolygonF{QPointF(c.x() + r * 0.3, c.y() - r * 0.7), QPointF(c.x() + r, c.y()), QPointF(c.x() + r * 0.3, c.y() + r * 0.7)});
    } else if (hue == 7) {
        painter.drawArc(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), 60 * 16, 270 * 16);
        painter.drawPolyline(QPolygonF{QPointF(c.x() + r * 0.15, c.y() - r * 1.5), QPointF(c.x() + r * 0.62, c.y() - r * 0.86), QPointF(c.x() - r * 0.15, c.y() - r * 0.5)});
    } else {
        painter.drawLine(QPointF(c.x() - r * 0.75, c.y() + r * 0.75), QPointF(c.x() + r * 0.75, c.y() - r * 0.75));
        painter.drawLine(QPointF(c.x() - r, c.y() + r * 1.15), QPointF(c.x() + r, c.y() + r * 1.15));
    }
    painter.restore();
}
}

// the icon of a file's type (by its name: quick, nothing read from the disk), or of a folder; a null icon when the
// theme has none
static QIcon ngTypeIcon(bool folder, const QString &name)
{
    if (folder) {
        return QIcon::fromTheme(QStringLiteral("folder"));
    }
    static QMimeDatabase database;
    const QMimeType type = database.mimeTypeForFile(name, QMimeDatabase::MatchExtension);
    QIcon icon = QIcon::fromTheme(type.iconName());
    if (icon.isNull()) {
        icon = QIcon::fromTheme(type.genericIconName());
    }
    return icon;
}

NgRecentView::NgRecentView(QWidget *parent)
    : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    viewport()->setAutoFillBackground(false);
    viewport()->setMouseTracking(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // The list itself is asked for and compared with the one on show: what makes it is the work, and that is the same
    // for the few figures ng-recent sums it up in, which say nothing of what happened before they were first asked for
    m_watch = new NgRecentWatch(
        this,
        [this] {
            return m_url.isValid();
        },
        [this] {
            reload();
        });
}

QUrl NgRecentView::url() const
{
    return m_url;
}

void NgRecentView::setUrl(const QUrl &url)
{
    if (url == m_url) {
        lookAgain(); // (back to the list, or its place clicked: it stays as it was left, with what is new)
        return;
    }
    m_url = url;
    if (!m_whoChosen) {
        m_who = whoOf(url); // (nobody chose whose changes to show: the address asked for says it)
    }
    m_shown = false;
    m_selected.clear();
    verticalScrollBar()->setValue(0);
    reload();
}

void NgRecentView::refresh()
{
    reload(true);
    m_watch->front(); // (ng-recent may have answered with the list of a moment ago: once more after that)
}

void NgRecentView::lookAgain()
{
    m_watch->front();
}

bool NgRecentView::isOpen(const QString &id) const
{
    // Operations show their first files from the start: what was changed is in sight at a glance, at the price of
    // some room (RECENT_GROUPS=closed: one line each until it is clicked). A click turns either way round
    static const bool openAtFirst = ngSetting("RECENT_GROUPS").toLower() != QLatin1String("closed");
    const int generation = ngSettingsGeneration();
    static int seen = generation;
    static bool current = openAtFirst;
    if (generation != seen) {
        seen = generation;
        current = ngSetting("RECENT_GROUPS").toLower() != QLatin1String("closed");
    }
    // (a list narrowed to one folder is there to be read whole: its operations are open, a click closes one)
    return (current || !m_folder.isEmpty()) != m_toggled.contains(id);
}

QUrl NgRecentView::listUrl() const
{
    // ng-recent keeps what was done on its own in a list apart, and has one with both
    QUrl url = m_url;
    url.setPath(m_who == 2 ? QStringLiteral("/automatic") : m_who == 3 ? QStringLiteral("/all") : QStringLiteral("/"));
    return url;
}

int NgRecentView::whoOf(const QUrl &url)
{
    return url.path() == QLatin1String("/automatic") ? 2 : url.path() == QLatin1String("/all") ? 3 : 1;
}

void NgRecentView::setFilters(int events, int kinds, int who)
{
    // (0: no choice was made in this view. Then the list is the one its address names, "ngrecent:/automatic" too)
    m_whoChosen = who >= 1 && who <= 3;
    who = m_whoChosen ? who : whoOf(m_url);
    if (events == m_events && kinds == m_kinds && who == m_who) {
        return;
    }
    const bool again = events != m_events || who != m_who; // (another list, or the same one with other lines: asked again)
    m_events = events;
    m_kinds = kinds;
    m_who = who;
    verticalScrollBar()->setValue(0);
    if (again) {
        m_shown = false;
        if (m_url.isValid()) {
            reload();
        }
    } else {
        applyKinds();
    }
}

int NgRecentView::eventFilter() const
{
    return m_events;
}

int NgRecentView::kindFilter() const
{
    return m_kinds;
}

// the kind of a line: a file's by its name; things done in one go count as a folder
static int kindBit(const QString &name, bool folder, const QString &mime)
{
    return 1 << int(ngKindFor(name, folder, mime).category);
}

void NgRecentView::applyKinds()
{
    // A file or a folder is kept by its own kind. Things done in one go are not a kind of file: one is kept when
    // files of the kinds asked for are among the ones it holds, and shows only those (known once its files are
    // read: until then it is there, and goes if it has none)
    m_entries.clear();
    for (const Entry &entry : std::as_const(m_listed)) {
        if (m_kinds == 0 || entry.group || (m_kinds & kindBit(entry.name, entry.folder, entry.mime))) {
            m_entries.append(entry);
        }
    }
    m_hover = -1;
    m_buttons.clear(); // (by number of entry: none until they are drawn again)
    // (the files of every operation are read once, open or not: the filter by kind and the numbers of each kind
    // need them all)
    for (Entry &entry : m_entries) {
        if (!entry.group) {
            continue;
        }
        const auto members = m_members.constFind(entry.id);
        if (members == m_members.cend()) {
            loadChildren(entry.id, entry.url);
            continue;
        }
        entry.listed = members->size();
        entry.loaded = true;
        entry.children.clear();
        for (const Entry &child : *members) {
            if (m_kinds == 0 || (m_kinds & kindBit(child.name, false, child.mime))) {
                entry.children.append(child);
            }
        }
        if (isOpen(entry.id)) {
            requestPreviews(entry.children.mid(0, m_showAll.contains(entry.id) ? 300 : s_shownChildren));
        }
    }
    requestPreviews(m_entries);
    layoutRows();
    Q_EMIT shownChanged();
}

static void readEntries(const KIO::UDSEntryList &list, QList<int> *hues, const std::function<void(const KIO::UDSEntry &, int)> &add)
{
    Q_UNUSED(hues)
    for (const KIO::UDSEntry &entry : list) {
        if (entry.stringValue(KIO::UDSEntry::UDS_NAME) == QLatin1String(".")) {
            continue;
        }
        int kind = entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 8).toInt();
        if (kind == 6) {
            const int made = entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 14).toInt();
            kind = made == 1 ? 0 : made == 2 ? 1 : 2;
        }
        add(entry, entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 11) == QLatin1String("automatic") ? 7 : kind);
    }
}

bool NgRecentView::same(const QList<Entry> &a, const QList<Entry> &b)
{
    return std::equal(a.cbegin(), a.cend(), b.cbegin(), b.cend(), [](const Entry &x, const Entry &y) {
        return x.path == y.path && x.url == y.url && x.when == y.when && x.size == y.size && x.hue == y.hue && x.count == y.count && x.made == y.made && x.what == y.what && x.name == y.name
            && x.folder == y.folder;
    });
}

void NgRecentView::forgetOldPictures(const QList<Entry> &before, const QList<Entry> &now)
{
    // a file that changed gets its picture anew; the old one stays until the new one is there
    QHash<QString, std::pair<qint64, qint64>> known;
    for (const Entry &entry : before) {
        known.insert(entry.path, {entry.when, entry.size});
    }
    for (const Entry &entry : now) {
        const auto it = known.constFind(entry.path);
        if (it != known.cend() && *it != std::pair(entry.when, entry.size)) {
            m_previewAsked.remove(entry.path);
        }
    }
}

void NgRecentView::reload(bool everything)
{
    if (!m_url.isValid()) {
        return;
    }
    if (m_loading) {
        m_again = true;
        m_everything |= everything;
        return;
    }
    m_loading = true;
    m_again = false;
    m_everything = everything;
    m_watch->started();
    auto fresh = std::make_shared<QList<Entry>>();
    // (what was only opened is not in the list unless asked for: ng-recent adds it with "opened=1")
    QUrl asked = listUrl();
    if (m_events & 4) {
        QUrlQuery query(asked);
        query.addQueryItem(QStringLiteral("opened"), QStringLiteral("1"));
        asked.setQuery(query);
    }
    const int filter = m_events | (m_who << 8);
    KIO::ListJob *job = KIO::listDir(asked, KIO::HideProgressInfo);
    const QUrl url = m_url;
    connect(job, &KIO::ListJob::entries, this, [fresh](KIO::Job *, const KIO::UDSEntryList &list) {
        readEntries(list, nullptr, [&fresh](const KIO::UDSEntry &entry, int hue) {
            Entry e;
            e.group = entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 8) == QLatin1String("6");
            e.name = entry.stringValue(KIO::UDSEntry::UDS_DISPLAY_NAME);
            e.url = QUrl(entry.stringValue(KIO::UDSEntry::UDS_URL));
            e.path = e.group ? entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 9) : entry.stringValue(KIO::UDSEntry::UDS_LOCAL_PATH);
            e.what = entry.stringValue(KIO::UDSEntry::UDS_COMMENT);
            e.mime = entry.stringValue(KIO::UDSEntry::UDS_MIME_TYPE);
            e.folder = entry.isDir();
            e.size = e.folder ? -1 : entry.numberValue(KIO::UDSEntry::UDS_SIZE, -1);
            e.when = entry.numberValue(KIO::UDSEntry::UDS_ACCESS_TIME, 0);
            e.hue = hue;
            e.count = entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 10).toInt();
            e.made = entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 14).toInt();
            e.automatic = hue == 7;
            e.by = byWhom(entry);
            e.id = e.group ? e.url.path().section(QLatin1Char('/'), -1) : QString();
            fresh->append(e);
        });
    });
    connect(job, &KJob::result, this, [this, job, fresh, url, filter] {
        m_loading = false;
        m_watch->ended();
        if (m_again || url != m_url || filter != (m_events | (m_who << 8))) {
            reload(m_everything);
            return;
        }
        if (job->error()) {
            if (!m_shown) {
                m_shown = true;
                viewport()->update();
            }
            return;
        }
        // the hues: 0 new, 1 added, 2 modified, 3 downloaded, 4 made by an action, 5 opened, 7 on its own
        fresh->removeIf([filter = filter & 0xff](const Entry &entry) {
            const bool made = entry.hue == 0 || entry.hue == 1 || entry.hue == 3 || entry.hue == 4;
            if (filter == 0) {
                return entry.hue == 5; // (everything that was made or changed: not what was only opened)
            }
            // (what was done on its own, 7, is in a list of its own and goes with any choice there)
            return !(((filter & 1) && made) || ((filter & 2) && entry.hue == 2) || ((filter & 4) && entry.hue == 5) || entry.hue == 7);
        });
        std::stable_sort(fresh->begin(), fresh->end(), [](const Entry &a, const Entry &b) {
            return a.when > b.when;
        });
        const bool unchanged = m_shown && m_laidOut == QDate::currentDate() && same(*fresh, m_listed);
        if (unchanged && !m_everything) {
            return; // (nothing is drawn again)
        }
        if (!unchanged) {
            m_changed = true;
            forgetOldPictures(m_listed, *fresh);
            m_listed = *fresh;
        }
        // (the operations may hold other files now: read again. Of a list on show the ones known stay meanwhile)
        if (!m_shown) {
            m_members.clear();
        } else {
            QSet<QString> operations;
            for (const Entry &entry : std::as_const(m_listed)) {
                operations.insert(entry.id);
            }
            m_members.removeIf([&operations](const auto &it) {
                return !operations.contains(it.key());
            });
        }
        m_membersAsked.clear();
        ++m_generation;
        // the files of every operation are read before the list is shown: shown at once, the list was laid out
        // again at each operation's answer and moved for seconds on its first opening (2026-12-04). Shown anyway
        // after a moment and a half if some answers are slow
        m_childrenPending = 0;
        for (const Entry &entry : std::as_const(m_listed)) {
            if (entry.group) {
                loadChildren(entry.id, entry.url);
            }
        }
        if (m_childrenPending == 0) {
            m_settling = false;
            showFresh();
            return;
        }
        m_settling = true;
        const int generation = m_generation;
        QTimer::singleShot(1500, this, [this, generation] {
            if (generation == m_generation && m_settling) {
                m_settling = false;
                showFresh();
            }
        });
    });
}

QString NgRecentView::keyOf(const Row &row) const
{
    const Entry *entry = entryOf(row);
    if (!entry || row.type == Row::Day || row.type == Row::Banner) {
        return QString();
    }
    // (with the times: what changed again goes to the top, and what is read does not go there with it)
    const Entry &owner = m_entries.at(row.entry);
    return QStringList{QString::number(row.type), owner.id, QString::number(owner.when), entry->path, QString::number(entry->when)}.join(QLatin1Char('\n'));
}

void NgRecentView::showFresh()
{
    if (!m_changed) {
        return;
    }
    const bool first = !m_shown;
    if (!first
        && (NgRecentWatch::busy() || (m_glide && m_glide->state() == QAbstractAnimation::Running)
            || (m_press.isValid() && m_press.elapsed() < QApplication::doubleClickInterval()))) {
        // (a line must not move from under a click, a drag or an open menu)
        if (!m_waiting) {
            m_waiting = true;
            QTimer::singleShot(300, this, [this] {
                m_waiting = false;
                showFresh();
            });
        }
        return;
    }
    m_changed = false;
    m_shown = true;
    // What is being read stays where it is when lines come in above it: the first line in sight that is still there
    // keeps its place. At the very top the list stays at the top, and shows what is new
    QScrollBar *bar = verticalScrollBar();
    const int before = bar->value();
    QList<std::pair<QString, int>> read;
    if (before > 0) {
        for (const Row &row : std::as_const(m_rows)) {
            if (row.rect.bottom() > before && row.rect.top() < before + viewport()->height()) {
                if (const QString key = keyOf(row); !key.isEmpty()) {
                    read.append({key, row.rect.top() - before});
                }
            }
        }
    }
    applyKinds();
    if (before > 0) {
        QHash<QString, int> places;
        for (const Row &row : std::as_const(m_rows)) {
            if (const QString key = keyOf(row); !key.isEmpty()) {
                places.insert(key, row.rect.top());
            }
        }
        int target = before;
        for (const auto &[key, offset] : std::as_const(read)) {
            if (const auto place = places.constFind(key); place != places.cend()) {
                target = qMax(1, *place - offset);
                break;
            }
        }
        bar->setValue(target);
    }
    if (viewport()->underMouse()) {
        m_hover = rowAt(viewport()->mapFromGlobal(QCursor::pos()));
    }
    Q_EMIT contentChanged();
    if (!first) {
        Q_EMIT listUpdated();
    }
}

void NgRecentView::loadChildren(const QString &id, const QUrl &url)
{
    if (m_membersAsked.contains(id)) {
        return;
    }
    m_membersAsked.insert(id);
    ++m_childrenPending;
    const int generation = m_generation; // (an answer to a question of before the last reload is not this list's)
    auto fresh = std::make_shared<QList<Entry>>();
    KIO::ListJob *job = KIO::listDir(url, KIO::HideProgressInfo);
    connect(job, &KIO::ListJob::entries, this, [fresh](KIO::Job *, const KIO::UDSEntryList &list) {
        readEntries(list, nullptr, [&fresh](const KIO::UDSEntry &entry, int hue) {
            if (entry.isDir()) {
                return; // (the folders an operation made are not what one opens it for)
            }
            Entry e;
            e.name = entry.stringValue(KIO::UDSEntry::UDS_DISPLAY_NAME);
            e.url = QUrl(entry.stringValue(KIO::UDSEntry::UDS_URL));
            e.path = entry.stringValue(KIO::UDSEntry::UDS_LOCAL_PATH);
            e.what = entry.stringValue(KIO::UDSEntry::UDS_COMMENT);
            e.mime = entry.stringValue(KIO::UDSEntry::UDS_MIME_TYPE);
            e.size = entry.numberValue(KIO::UDSEntry::UDS_SIZE, -1);
            e.when = entry.numberValue(KIO::UDSEntry::UDS_ACCESS_TIME, 0);
            e.hue = hue;
            e.by = byWhom(entry);
            fresh->append(e);
        });
    });
    connect(job, &KJob::result, this, [this, job, fresh, id, generation] {
        if (generation != m_generation || !m_membersAsked.contains(id)) {
            return; // (the list was read again meanwhile: asked anew)
        }
        m_childrenPending = qMax(0, m_childrenPending - 1);
        std::stable_sort(fresh->begin(), fresh->end(), [](const Entry &a, const Entry &b) {
            return a.name.localeAwareCompare(b.name) < 0;
        });
        const auto known = m_members.constFind(id);
        if (known == m_members.cend() || (!job->error() && !same(*known, *fresh))) {
            m_changed = true;
            forgetOldPictures(m_members.value(id), *fresh);
            m_members.insert(id, *fresh);
        }
        if (m_settling && m_childrenPending > 0) {
            return; // (a fresh list: shown once all its operations are in)
        }
        m_settling = false;
        showFresh();
    });
}

QMap<QDate, uint> NgRecentView::dayCounts() const
{
    QMap<QDate, uint> days;
    for (const Entry &entry : std::as_const(m_entries)) {
        const QDate day = QDateTime::fromSecsSinceEpoch(entry.when).date();
        if (!entry.group) {
            ++days[day];
        } else {
            // (its files as the list shows them, once read; until then as many as ng-recent said it holds)
            days[day] += entry.loaded ? uint(entry.children.size()) : uint(qMax(entry.listed, entry.count));
        }
    }
    return days;
}

QList<int> NgRecentView::kindCounts() const
{
    // the files and folders of the list by kind, with the ones inside the operations (which are not a kind
    // themselves)
    QList<int> counts(int(NgKind::CategoryCount), 0);
    for (const Entry &entry : std::as_const(m_listed)) {
        if (!entry.group) {
            ++counts[int(ngKindFor(entry.name, entry.folder, entry.mime).category)];
        }
    }
    for (const QList<Entry> &members : std::as_const(m_members)) {
        for (const Entry &child : members) {
            ++counts[int(ngKindFor(child.name, false, child.mime).category)];
        }
    }
    return counts;
}

void NgRecentView::requestPreviews(const QList<Entry> &entries)
{
    KFileItemList items;
    for (const Entry &entry : entries) {
        const bool pictured = entry.mime.startsWith(QLatin1String("image/")) || entry.mime.startsWith(QLatin1String("video/")) || entry.mime == QLatin1String("application/pdf");
        if (!entry.group && !entry.folder && pictured && !entry.path.isEmpty() && !m_previewAsked.contains(entry.path) && items.size() < 80) {
            m_previewAsked.insert(entry.path);
            items.append(KFileItem(QUrl::fromLocalFile(entry.path), entry.mime));
        }
    }
    if (items.isEmpty()) {
        return;
    }
    if (m_previews.size() > 600) {
        m_previews.clear();
        m_previewAsked.clear();
    }
    auto *job = new KIO::PreviewJob(items, QSize(128, 128));
    job->setScaleType(KIO::PreviewJob::Scaled);
    connect(job, &KIO::PreviewJob::gotPreview, this, [this](const KFileItem &item, const QPixmap &pixmap) {
        m_previews.insert(item.localPath(), pixmap);
        viewport()->update();
    });
}

void NgRecentView::layoutRows()
{
    m_rows.clear();
    m_buttons.clear();
    m_laidOut = QDate::currentDate();
    m_hover = -1; // (rows by number: none is under the pointer until it moves)
    m_hoverButton = -1;
    const QFontMetrics metrics(font());
    const int fileHeight = qMax(58, 2 * metrics.height() + 24);
    const int width = viewport()->width() - 12;
    const QDate today = QDate::currentDate();
    QDate day;
    int y = 4;
    if (!m_folder.isEmpty()) {
        // only one folder shows: said in a line of its own, with the way back
        Row banner;
        banner.type = Row::Banner;
        banner.rect = QRect(6, y + 2, width, metrics.height() + 20);
        m_rows.append(banner);
        y = banner.rect.bottom() + 5;
    }
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &entry = m_entries.at(i);
        if (!m_folder.isEmpty() && entry.path != m_folder && !entry.path.startsWith(m_folder + QLatin1Char('/'))) {
            continue;
        }
        if (entry.group && m_kinds != 0 && entry.loaded && entry.children.isEmpty()) {
            continue; // (none of its files is of the kinds asked for; before the day's title, which it must not leave alone)
        }
        const QDate date = QDateTime::fromSecsSinceEpoch(entry.when).date();
        if (date != day) {
            day = date;
            Row title;
            title.type = Row::Day;
            title.date = date;
            const int ago = date.daysTo(today);
            title.text = ago == 0 ? ngTr("Today", "Oggi") : ago == 1 ? ngTr("Yesterday", "Ieri") : QLocale().toString(date, QStringLiteral("dddd d MMMM"));
            title.rect = QRect(6, y + 6, width, metrics.height() + 8);
            m_rows.append(title);
            y = title.rect.bottom() + 1;
        }
        Row row;
        row.type = entry.group ? Row::Group : Row::File;
        row.entry = i;
        row.rect = QRect(6, y, width, fileHeight);
        m_rows.append(row);
        y += fileHeight + s_gap;
        if (entry.group && isOpen(entry.id)) {
            // (every file where the list is narrowed to one folder: that is what one asked to see)
            const int shown = (m_showAll.contains(entry.id) || !m_folder.isEmpty()) ? entry.children.size() : qMin(s_shownChildren, int(entry.children.size()));
            for (int c = 0; c < shown; ++c) {
                Row child;
                child.entry = i;
                child.child = c;
                child.rect = QRect(6 + 44, y, width - 44, fileHeight);
                m_rows.append(child);
                y += fileHeight + s_gap;
            }
            Row foot;
            foot.type = Row::Foot;
            foot.entry = i;
            foot.rect = QRect(6 + 44, y, width - 44, metrics.height() + 22);
            m_rows.append(foot);
            y += foot.rect.height() + s_gap + 4;
        }
    }
    m_contentHeight = y + 8;
    verticalScrollBar()->setRange(0, qMax(0, m_contentHeight - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(fileHeight / 2);
    viewport()->update();
}

const NgRecentView::Entry *NgRecentView::entryOf(const Row &row) const
{
    if (row.entry < 0 || row.entry >= m_entries.size()) {
        return nullptr;
    }
    const Entry &entry = m_entries.at(row.entry);
    if (row.child >= 0) {
        return row.child < entry.children.size() ? &entry.children.at(row.child) : nullptr;
    }
    return &entry;
}

int NgRecentView::rowAt(const QPoint &pos) const
{
    const QPoint at = pos + QPoint(0, verticalScrollBar()->value());
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).type != Row::Day && m_rows.at(i).type != Row::Banner && m_rows.at(i).rect.contains(at)) {
            return i;
        }
    }
    return -1;
}

void NgRecentView::paintEntry(QPainter &painter, const Row &row, const Entry &entry, bool hovered)
{
    const QPalette pal = palette();
    const bool dark = ngIsDark(pal);
    const QColor ink = pal.color(QPalette::Text);
    const QColor dim = faded(ink, 0.62);
    const QColor hue = hueColor(entry.hue, dark);
    const QRectF card = row.rect;
    const bool child = row.child >= 0;
    const bool selected = !entry.group && !m_selected.isEmpty() && entry.path == m_selected;
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(selected ? QPen(faded(pal.color(QPalette::Highlight), 0.9), 1.2) : Qt::NoPen);
    // a card: a veil of the text's colour on the window (lighter for what is inside an operation)
    const qreal veil = (dark ? 0.075 : 0.055) * (child ? 0.6 : 1) + (hovered ? 0.05 : 0) + (selected ? 0.04 : 0);
    painter.setBrush(dark ? faded(QColor(255, 255, 255), veil) : faded(QColor(255, 255, 255), 0.42 + veil * 4));
    painter.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

    QFont plain = font();
    QFont bold = plain;
    bold.setWeight(QFont::DemiBold);
    QFont small = plain;
    small.setPointSizeF(plain.pointSizeF() * 0.92);
    const QFontMetrics metrics(plain), smallMetrics(small), boldMetrics(bold);
    const int x0 = row.rect.left();
    const int midY = row.rect.center().y();
    int x = x0 + 12;
    if (entry.group) {
        // the twisty, then the sign of what was done
        const bool open = isOpen(entry.id);
        QPainterPath twisty;
        const QPointF c(x + 8, midY);
        if (open) {
            twisty.moveTo(c.x() - 5, c.y() - 3);
            twisty.lineTo(c.x() + 5, c.y() - 3);
            twisty.lineTo(c.x(), c.y() + 4);
        } else {
            twisty.moveTo(c.x() - 3, c.y() - 5);
            twisty.lineTo(c.x() - 3, c.y() + 5);
            twisty.lineTo(c.x() + 4, c.y());
        }
        twisty.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(faded(ink, 0.7));
        painter.drawPath(twisty);
        x += 30;
        const int side = qMin(row.rect.height() - 14, 46);
        paintSign(painter, QRectF(x, midY - side / 2.0, side, side), entry.hue, hue);
        x += side + 12;
    } else {
        if (!child) {
            x += 30; // (in line with the names of the operations)
        }
        // the file: its picture when it has one, else a small sheet with its extension in the colour of what happened
        const int tileH = row.rect.height() - 12, tileW = qRound(tileH * 0.86);
        const QRectF tile(x, midY - tileH / 2.0, tileW, tileH);
        const QPixmap preview = m_previews.value(entry.path);
        QPainterPath clip;
        clip.addRoundedRect(tile, 6, 6);
        if (!preview.isNull()) {
            painter.save();
            painter.setClipPath(clip);
            const QPixmap scaled = preview.scaled((tile.size() * devicePixelRatioF()).toSize(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            const QSizeF shown = scaled.size() / devicePixelRatioF();
            painter.drawPixmap(QRectF(tile.center().x() - shown.width() / 2, tile.center().y() - shown.height() / 2, shown.width(), shown.height()), scaled, scaled.rect());
            painter.restore();
            painter.setPen(QPen(faded(ink, 0.18), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(tile.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        } else if (const QIcon typeIcon = ngTypeIcon(entry.folder, entry.name.isEmpty() ? entry.path : entry.name); !typeIcon.isNull()) {
            // the icon of its type from the icon theme, as everywhere else in Dolphin NG (2026-12-04: the dark sheet
            // with the extension read as a row of black squares, whatever the type)
            const qreal side = qMin(tile.width(), tile.height());
            typeIcon.paint(&painter, QRectF(tile.center().x() - side / 2, tile.center().y() - side / 2, side, side).toRect());
        } else {
            painter.setPen(QPen(faded(ink, 0.14), 1));
            painter.setBrush(dark ? faded(QColor(0, 0, 0), 0.28) : faded(QColor(255, 255, 255), 0.75));
            painter.drawRoundedRect(tile.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
            QFont tiny = bold;
            tiny.setPointSizeF(plain.pointSizeF() * 0.72);
            painter.setFont(tiny);
            painter.setPen(hue);
            const QString extension = entry.folder ? ngTr("DIR", "DIR") : QFileInfo(entry.name).suffix().left(4).toUpper();
            painter.drawText(tile.adjusted(5, 0, -3, -4), Qt::AlignLeft | Qt::AlignBottom, extension.isEmpty() ? QStringLiteral("·") : extension);
        }
        x += tileW + 12;
    }

    // from the right: the time, the size, for an operation how many files; what happened takes the middle
    const int right = row.rect.right() - 14;
    const int timeW = 64, sizeW = 84;
    const QDateTime when = QDateTime::fromSecsSinceEpoch(entry.when);
    painter.setFont(small);
    painter.setPen(dim);
    painter.drawText(QRect(right - timeW, row.rect.top(), timeW, row.rect.height()), Qt::AlignRight | Qt::AlignVCenter, QLocale().toString(when.time(), QLocale::ShortFormat));
    if (entry.size >= 0) {
        painter.drawText(QRect(right - timeW - sizeW, row.rect.top(), sizeW, row.rect.height()), Qt::AlignRight | Qt::AlignVCenter, QLocale().formattedDataSize(entry.size, 1));
    }
    const int infoRight = right - timeW - sizeW - 16;
    const int whatLeft = x0 + qRound(row.rect.width() * (child ? 0.50 : 0.52));
    const bool room = infoRight - whatLeft > 120;
    int nameRight = room ? whatLeft - 16 : infoRight;
    if (entry.group) {
        // how many files, on a pill
        painter.setFont(bold);
        const QString count = QLocale().toString(entry.count) + QLatin1Char(' ') + (ngTrn(entry.count, "file", "files", "file", "file"));
        const int pillW = boldMetrics.horizontalAdvance(count) + 22, pillH = boldMetrics.height() + 8;
        const QRectF pill(infoRight - pillW, midY - pillH / 2.0, pillW, pillH);
        painter.setPen(QPen(faded(ink, 0.16), 1));
        painter.setBrush(faded(ink, dark ? 0.10 : 0.06));
        painter.drawRoundedRect(pill, pillH / 2.0, pillH / 2.0);
        painter.setPen(ink);
        painter.drawText(pill, Qt::AlignCenter, count);
        nameRight = int(pill.left()) - 16;
    } else if (room) {
        // what happened; the application that did it stands out
        const QString what = smallMetrics.elidedText(entry.what, Qt::ElideRight, infoRight - whatLeft);
        const int byAt = entry.by.isEmpty() ? -1 : int(what.lastIndexOf(entry.by));
        const int baseline = midY + (smallMetrics.ascent() - smallMetrics.descent()) / 2;
        painter.setFont(small);
        if (byAt >= 0 && what == entry.what) {
            painter.setPen(dim);
            painter.drawText(whatLeft, baseline, what.left(byAt));
            int at = whatLeft + smallMetrics.horizontalAdvance(what.left(byAt));
            QFont strong = small;
            strong.setWeight(QFont::DemiBold);
            painter.setFont(strong);
            painter.setPen(hue);
            painter.drawText(at, baseline, entry.by);
            at += QFontMetrics(strong).horizontalAdvance(entry.by);
            painter.setFont(small);
            painter.setPen(dim);
            painter.drawText(at, baseline, what.mid(byAt + entry.by.size()));
        } else {
            painter.setPen(entry.hue >= 0 && entry.hue != 5 ? hue : dim);
            painter.drawText(whatLeft, baseline, what);
        }
    }

    // the name, and under it where it is (for an operation: where, and who did it)
    QString title = entry.name;
    QString under = homed(entry.group ? entry.path : QFileInfo(entry.path).path());
    if (entry.group) {
        title = (entry.made == 1 ? ngTr("New files in %1", "Nuovi file in %1") : entry.made == 2 ? ngTr("Files added to %1", "File aggiunti in %1") : ngTr("Files modified in %1", "File modificati in %1"))
                    .arg(entry.name);
        if (entry.automatic) {
            under += QStringLiteral(" · ") + ngTr("automatic", "automatico") + (entry.by.isEmpty() ? QString() : QStringLiteral(" (") + entry.by + QLatin1Char(')'));
        } else if (!entry.by.isEmpty()) {
            under += QStringLiteral(" · ") + ngTr("with %1", "con %1").arg(entry.by);
        }
    } else if (!room) {
        under = entry.what + QStringLiteral(" · ") + under;
    }
    const int textW = qMax(40, nameRight - x);
    const int lineGap = 2;
    const int top = midY - (boldMetrics.height() + lineGap + smallMetrics.height()) / 2;
    painter.setFont(bold);
    painter.setPen(ink);
    painter.drawText(x, top + boldMetrics.ascent(), boldMetrics.elidedText(title, Qt::ElideMiddle, textW));
    painter.setFont(small);
    painter.setPen(dim);
    painter.drawText(x, top + boldMetrics.height() + lineGap + smallMetrics.ascent(), smallMetrics.elidedText(under, Qt::ElideMiddle, textW));
}

void NgRecentView::paintFoot(QPainter &painter, const Row &row, const Entry &entry)
{
    const QPalette pal = palette();
    const bool dark = ngIsDark(pal);
    const QColor ink = pal.color(QPalette::Text);
    QFont small = font();
    small.setPointSizeF(small.pointSizeF() * 0.92);
    const QFontMetrics metrics(small);
    painter.setFont(small);
    int x = row.rect.left() + 12;
    const int midY = row.rect.center().y();
    const bool all = m_showAll.contains(entry.id) || !m_folder.isEmpty();
    const int shown = all ? entry.children.size() : qMin(s_shownChildren, int(entry.children.size()));
    const int more = qMax(0, (m_kinds != 0 ? int(entry.children.size()) : entry.count) - shown);
    QString lead;
    if (!entry.loaded) {
        lead = ngTr("Reading…", "Lettura…");
    } else if (more > 0) {
        lead = m_kinds != 0 ? ngTrn(more, "and %1 more of this kind", "and %1 more of this kind", "e altri %1 di questo tipo", "e altri %1 di questo tipo").arg(QLocale().toString(more))
                            : ngTrn(more, "and %1 more file", "and %1 more files", "e %1 altro file", "e altri %1 file").arg(QLocale().toString(more));
    } else if (m_kinds != 0 && entry.listed < entry.count) {
        // (the first files of a long operation are listed one by one: the kinds were looked for among those)
        lead = ngTrn(entry.listed, "looked for among the first %1 file", "looked for among the first %1 files", "cercati tra i primi %1 file", "cercati tra i primi %1 file").arg(QLocale().toString(entry.listed));
    }
    if (!lead.isEmpty()) {
        painter.setPen(faded(ink, 0.62));
        painter.drawText(x, midY + (metrics.ascent() - metrics.descent()) / 2, lead);
        x += metrics.horizontalAdvance(lead) + 12;
    }
    struct Choice {
        int action;
        QString text;
    };
    QList<Choice> choices;
    if (entry.loaded && !all && entry.children.size() > shown) {
        // (the first files of a long operation are kept one by one; the rest are only counted)
        choices.append({1, entry.children.size() < entry.count ? ngTr("Show the first %1", "Mostra i primi %1").arg(entry.children.size()) : ngTr("Show all", "Mostra tutti")});
    }
    choices.append({2, ngTr("Open the folder", "Apri la cartella")});
    choices.append({3, ngTr("Hide this operation", "Nascondi questa operazione")});
    choices.append({4, ngTr("Always leave this folder out", "Escludi sempre questa cartella")});
    for (const Choice &choice : std::as_const(choices)) {
        const int w = metrics.horizontalAdvance(choice.text) + 24, h = metrics.height() + 10;
        if (x + w > row.rect.right() - 6) {
            break;
        }
        const QRect rect(x, midY - h / 2, w, h);
        const bool hovered = m_hoverButton >= 0 && m_hoverButton < m_buttons.size() && m_buttons.at(m_hoverButton).entry == row.entry && m_buttons.at(m_hoverButton).action == choice.action;
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(faded(ink, hovered ? 0.34 : 0.18), 1));
        painter.setBrush(faded(ink, (dark ? 0.09 : 0.05) + (hovered ? 0.07 : 0)));
        painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), h / 2.0, h / 2.0);
        painter.setPen(ink);
        painter.drawText(rect, Qt::AlignCenter, choice.text);
        m_buttons.append({rect, row.entry, choice.action});
        x += w + 8;
    }
}

void NgRecentView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    const int offset = verticalScrollBar()->value();
    painter.translate(0, -offset);
    const QRect visible(0, offset, viewport()->width(), viewport()->height());
    const QPalette pal = palette();
    const bool dark = ngIsDark(pal);
    m_buttons.clear();
    if (m_rows.isEmpty()) { // (no entries, or only operations none of whose files is of the kinds asked for)
        painter.setPen(faded(pal.color(QPalette::Text), 0.6));
        painter.drawText(QRect(0, offset, viewport()->width(), viewport()->height()), Qt::AlignCenter,
                         !m_shown ? ngTr("Reading what happened lately…", "Lettura di ciò che è successo di recente…")
                             : m_events == 0 && m_kinds == 0 ? ngTr("Nothing happened lately", "Non è successo nulla di recente")
                                             : ngTr("Nothing of this kind lately", "Niente di questo tipo di recente"));
        return;
    }
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row &row = m_rows.at(i);
        if (!row.rect.intersects(visible)) {
            continue;
        }
        if (row.type == Row::Day) {
            QFont title = font();
            title.setWeight(QFont::Bold);
            title.setPointSizeF(title.pointSizeF() * 0.94);
            painter.setFont(title);
            painter.setPen(faded(pal.color(QPalette::Text), 0.66));
            painter.drawText(row.rect.adjusted(8, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, row.text);
            continue;
        }
        if (row.type == Row::Banner) {
            const QColor ink = pal.color(QPalette::Text);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(faded(pal.color(QPalette::Highlight), dark ? 0.22 : 0.14));
            painter.drawRoundedRect(QRectF(row.rect), 10, 10);
            painter.setFont(font());
            const QFontMetrics metrics(font());
            const QString text = ngTr("Only what is in %1", "Solo ciò che è in %1").arg(homed(m_folder));
            const QString back = ngTr("Show everything", "Mostra tutto");
            const int w = metrics.horizontalAdvance(back) + 24, h = metrics.height() + 10;
            const QRect button(row.rect.right() - w - 8, row.rect.center().y() - h / 2, w, h);
            painter.setPen(ink);
            painter.drawText(row.rect.adjusted(12, 0, -w - 20, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             metrics.elidedText(text, Qt::ElideMiddle, row.rect.width() - w - 32));
            painter.setPen(QPen(faded(ink, 0.24), 1));
            painter.setBrush(faded(ink, dark ? 0.10 : 0.06));
            painter.drawRoundedRect(QRectF(button).adjusted(0.5, 0.5, -0.5, -0.5), h / 2.0, h / 2.0);
            painter.setPen(ink);
            painter.drawText(button, Qt::AlignCenter, back);
            m_buttons.append({button, -1, 5});
            continue;
        }
        const Entry &owner = m_entries.at(row.entry);
        if (row.type == Row::Foot) {
            paintFoot(painter, row, owner);
            continue;
        }
        if (const Entry *entry = entryOf(row)) {
            paintEntry(painter, row, *entry, i == m_hover);
        }
    }
    // what is inside an open operation hangs from a line in its colour
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row &row = m_rows.at(i);
        if (row.type != Row::Group || !isOpen(m_entries.at(row.entry).id)) {
            continue;
        }
        int bottom = row.rect.bottom();
        for (int j = i + 1; j < m_rows.size() && m_rows.at(j).entry == row.entry && m_rows.at(j).type != Row::Group; ++j) {
            bottom = m_rows.at(j).rect.bottom();
        }
        if (bottom > row.rect.bottom() && QRect(0, row.rect.bottom(), 10, bottom - row.rect.bottom()).intersects(visible)) {
            painter.setPen(QPen(faded(hueColor(m_entries.at(row.entry).hue, dark), 0.55), 2, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(row.rect.left() + 32, row.rect.bottom() + 6), QPointF(row.rect.left() + 32, bottom - 2));
        }
    }
}

void NgRecentView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    layoutRows();
}

void NgRecentView::scrollContentsBy(int, int)
{
    viewport()->update();
}

void NgRecentView::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint at = event->pos() + QPoint(0, verticalScrollBar()->value());
    int button = -1;
    for (int i = 0; i < m_buttons.size(); ++i) {
        if (m_buttons.at(i).rect.contains(at)) {
            button = i;
        }
    }
    const int row = rowAt(event->pos());
    const bool clickable = button >= 0 || (row >= 0 && m_rows.at(row).type != Row::Foot);
    viewport()->setCursor(clickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (row != m_hover || button != m_hoverButton) {
        m_hover = row;
        m_hoverButton = button;
        viewport()->update();
    }
}

void NgRecentView::leaveEvent(QEvent *event)
{
    m_hover = -1;
    m_hoverButton = -1;
    viewport()->update();
    QAbstractScrollArea::leaveEvent(event);
}

void NgRecentView::open(const Entry &entry)
{
    if (entry.path.isEmpty()) {
        return;
    }
    if (entry.folder || entry.group) {
        Q_EMIT folderRequested(QUrl::fromLocalFile(entry.path));
        return;
    }
    auto *job = new KIO::OpenUrlJob(QUrl::fromLocalFile(entry.path), entry.mime);
    job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, window()));
    job->start();
}

void NgRecentView::showDay(const QDate &day)
{
    // (the days come newest first: the one asked for, or the first that is earlier)
    int target = verticalScrollBar()->maximum();
    for (const Row &row : std::as_const(m_rows)) {
        if (row.type == Row::Day && row.date <= day) {
            target = qMin(target, qMax(0, row.rect.top() - 6));
            break;
        }
    }
    // the list glides there, so that one sees which way and how far it went; at once where animations are off
    QScrollBar *bar = verticalScrollBar();
    if (m_glide) {
        m_glide->stop();
    }
    const int distance = qAbs(target - bar->value());
    if (distance == 0 || style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, this) <= 0) {
        bar->setValue(target);
        return;
    }
    if (!m_glide) {
        m_glide = new QPropertyAnimation(bar, "value", this);
        m_glide->setEasingCurve(QEasingCurve::OutCubic);
    }
    // (longer for a longer way, within bounds: a jump across two weeks is not a blur, a step to yesterday not a wait)
    m_glide->setDuration(qBound(220, 180 + distance / 12, 520));
    m_glide->setStartValue(bar->value());
    m_glide->setEndValue(target);
    m_glide->start();
}

QString NgRecentView::folder() const
{
    return m_folder;
}

void NgRecentView::setFolder(const QString &folder)
{
    if (folder == m_folder) {
        return;
    }
    m_folder = folder;
    m_selected.clear();
    verticalScrollBar()->setValue(0);
    if (!m_folder.isEmpty()) {
        // (its operations show all their files now: the pictures of those that were not on show are asked for)
        for (const Entry &entry : std::as_const(m_entries)) {
            if (entry.group && (entry.path == m_folder || entry.path.startsWith(m_folder + QLatin1Char('/')))) {
                requestPreviews(entry.children.mid(0, 300));
            }
        }
    }
    layoutRows();
    Q_EMIT folderChanged();
}

void NgRecentView::act(const Button &button)
{
    if (button.action == 5) {
        setFolder(QString()); // (the line over a list narrowed to one folder: back to everything)
        return;
    }
    if (button.entry < 0 || button.entry >= m_entries.size()) {
        return;
    }
    const Entry entry = m_entries.at(button.entry);
    switch (button.action) {
    case 1:
        m_showAll.insert(entry.id);
        requestPreviews(entry.children);
        layoutRows();
        break;
    case 2:
        Q_EMIT folderRequested(QUrl::fromLocalFile(entry.path));
        break;
    case 3: {
        // ng-recent leaves out the operations listed here (its own settings: Dialog NG reads the same list)
        QSettings settings(QStringLiteral("ng-recent"), QStringLiteral("list"));
        QStringList hidden = settings.value(QStringLiteral("HiddenOperations")).toStringList();
        hidden.append(entry.id);
        settings.setValue(QStringLiteral("HiddenOperations"), hidden.mid(qMax(0, int(hidden.size()) - 500)));
        settings.sync();
        m_toggled.remove(entry.id);
        reload();
        break;
    }
    case 4: {
        // a line more in what the file change service leaves out for this user: it reads the file again at once
        const QString home = QDir::homePath();
        if (!entry.path.startsWith(home + QLatin1Char('/'))) {
            break;
        }
        m_toggled.remove(entry.id);
        leaveOut(entry.path.mid(home.size() + 1) + QLatin1Char('/'));
        break;
    }
    }
}

void NgRecentView::wheelEvent(QWheelEvent *event)
{
    if (m_glide) {
        m_glide->stop(); // (the wheel takes over from a glide under way)
    }
    QAbstractScrollArea::wheelEvent(event);
}

void NgRecentView::mousePressEvent(QMouseEvent *event)
{
    Q_EMIT pressed();
    if (event->button() != Qt::LeftButton) {
        return;
    }
    m_press.start();
    const QPoint at = event->pos() + QPoint(0, verticalScrollBar()->value());
    for (const Button &button : std::as_const(m_buttons)) {
        if (button.rect.contains(at)) {
            act(button);
            return;
        }
    }
    const int index = rowAt(event->pos());
    if (index < 0) {
        m_selected.clear();
        viewport()->update();
        return;
    }
    const Row row = m_rows.at(index);
    if (row.type == Row::Group) {
        // an operation opens in place, and closes
        const QString id = m_entries.at(row.entry).id;
        const bool wasOpen = isOpen(id);
        if (m_toggled.contains(id)) {
            m_toggled.remove(id);
        } else {
            m_toggled.insert(id);
        }
        if (wasOpen) {
            m_showAll.remove(id);
        } else {
            // (closed until now: the pictures of its first files were never asked for)
            requestPreviews(m_entries.at(row.entry).children.mid(0, s_shownChildren));
        }
        layoutRows();
        return;
    }
    if (row.type == Row::File) {
        if (const Entry *entry = entryOf(row)) {
            m_selected = entry->path;
            viewport()->update();
            if (style()->styleHint(QStyle::SH_ItemView_ActivateItemOnSingleClick, nullptr, this)) {
                open(*entry);
            }
        }
    }
}

void NgRecentView::mouseDoubleClickEvent(QMouseEvent *event)
{
    const int index = rowAt(event->pos());
    if (event->button() != Qt::LeftButton || index < 0 || m_rows.at(index).type != Row::File || style()->styleHint(QStyle::SH_ItemView_ActivateItemOnSingleClick, nullptr, this)) {
        return;
    }
    if (const Entry *entry = entryOf(m_rows.at(index))) {
        open(*entry);
    }
}

void NgRecentView::leaveOut(const QString &line)
{
    // a line more in what the file change service leaves out for this user: it reads the file again at once
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/ng-fsevents");
    QDir().mkpath(folder);
    QFile file(folder + QStringLiteral("/exclude"));
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        file.write((QLatin1Char('\n') + line + QLatin1Char('\n')).toUtf8());
        file.close();
    }
    QTimer::singleShot(3500, this, [this] {
        reload();
    }); // (the service reads the file again, and ng-recent keeps its list for three seconds)
}

void NgRecentView::contextMenuEvent(QContextMenuEvent *event)
{
    const int index = rowAt(event->pos());
    if (index < 0 || m_rows.at(index).type == Row::Foot) {
        return;
    }
    const Entry *found = entryOf(m_rows.at(index));
    if (!found || found->path.isEmpty()) {
        return;
    }
    const Entry entry = *found;
    QMenu menu(this);
    if (!entry.group) {
        menu.addAction(QIcon::fromTheme(QStringLiteral("document-open")), ngTr("Open", "Apri"), this, [this, entry] {
            open(entry);
        });
    }
    menu.addAction(QIcon::fromTheme(QStringLiteral("folder-open")), entry.group || entry.folder ? ngTr("Open the folder", "Apri la cartella") : ngTr("Open the folder it is in", "Apri la cartella che lo contiene"),
                   this, [this, entry] {
                       Q_EMIT folderRequested(QUrl::fromLocalFile(entry.group || entry.folder ? entry.path : QFileInfo(entry.path).path()));
                   });
    menu.addAction(QIcon::fromTheme(QStringLiteral("edit-copy")), ngTr("Copy the path", "Copia il percorso"), this, [entry] {
        QApplication::clipboard()->setText(entry.path);
    });
    // what the list should stop telling about: this kind of file by its ending, or this folder (a line more in the
    // file change service's exclusions; only what is in the home can be left out there)
    const QString home = QDir::homePath();
    if (entry.path.startsWith(home + QLatin1Char('/'))) {
        menu.addSeparator();
        if (entry.group || entry.folder) {
            menu.addAction(QIcon::fromTheme(QStringLiteral("view-hidden")), ngTr("Always leave this folder out", "Escludi sempre questa cartella"), this, [this, entry, home] {
                leaveOut(entry.path.mid(home.size() + 1) + QLatin1Char('/'));
            });
        } else {
            static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_+-]{1,16}$"));
            const QString ending = QFileInfo(entry.path).suffix().toLower();
            if (plain.match(ending).hasMatch()) {
                menu.addAction(QIcon::fromTheme(QStringLiteral("view-hidden")),
                               ngTr("Always leave this type of file out (*.%1)", "Escludi sempre questo tipo di file (*.%1)").arg(ending), this, [this, ending] {
                                   leaveOut(QStringLiteral("*.") + ending);
                               });
            }
        }
    }
    menu.exec(event->globalPos());
}

#include "moc_ngrecentview.cpp"
