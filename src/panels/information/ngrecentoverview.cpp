/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ngrecentoverview.h"

#include "kitemviews/kitemlistwidget.h"
#include "views/ngrecentview.h"
#include "views/ngrecentwatch.h"

#include <KIO/JobUiDelegateFactory>
#include <KIO/ListJob>
#include <KIO/OpenUrlJob>

#include <QApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSet>
#include <QTimer>

namespace
{
QColor faded(QColor colour, qreal alpha)
{
    colour.setAlphaF(alpha);
    return colour;
}

QString homed(QString path)
{
    const QString home = QDir::homePath();
    if (path == home || path.startsWith(home + QLatin1Char('/'))) {
        path.replace(0, home.size(), QLatin1Char('~'));
    }
    return path;
}

QString capitalised(QString text)
{
    if (!text.isEmpty()) {
        text[0] = text.at(0).toUpper();
    }
    return text;
}

QDBusMessage serviceCall(const QString &method, const QVariantList &arguments)
{
    QDBusMessage call =
        QDBusMessage::createMethodCall(QStringLiteral("org.ng.FsEvents1"), QStringLiteral("/org/ng/FsEvents1"), QStringLiteral("org.ng.FsEvents1"), method);
    call.setArguments(arguments);
    return call;
}
}

NgRecentOverview::NgRecentOverview(QWidget *parent)
    : QAbstractScrollArea(parent)
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    viewport()->setMouseTracking(true);
    verticalScrollBar()->setSingleStep(28); // (a notch of the wheel is three of these)
    // the panel's sheet is drawn 6 pixels inside the dock, with round corners (DolphinDockWidget::ngCardRect): what
    // scrolls stays inside it, at the foot too
    setViewportMargins(0, 6, 0, 12);
    const QDate today = QDate::currentDate();
    m_month = QDate(today.year(), today.month(), 1);
    m_selected = today;
    // (three times calmer than the list: these are figures of whole days)
    m_watch = new NgRecentWatch(
        this,
        [this] {
            return !listView();
        },
        [this] {
            refresh();
        },
        30000);
}

void NgRecentOverview::refresh()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_asked < 5000 || m_pending > 0) {
        // (not forgotten: what changed since the last answer is asked for when it is due)
        if (!m_askAgain) {
            m_askAgain = true;
            QTimer::singleShot(int(qBound(qint64(500), 5000 - (now - m_asked), qint64(5000))), this, [this] {
                m_askAgain = false;
                if (isVisible()) {
                    refresh();
                }
            });
        }
        return;
    }
    m_asked = now;
    m_watch->started();
    // two sources, put together when both have answered: the service knows every file it saw change, but only since
    // it runs; the list also has what the dates of the files tell, further back
    m_pending = 4;
    askService();
    askList();
}

void NgRecentOverview::askService()
{
    // three questions to the file change service, answered when it pleases: what happened to each file (the latest
    // two thousand of two weeks), how many each day holds, and the files worked on most often in a week
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 day = 24 * 3600 * 1000;
    auto done = [this] {
        if (--m_pending == 0) {
            digest();
        }
    };
    auto *events = new QDBusPendingCallWatcher(
        QDBusConnection::systemBus().asyncCall(serviceCall(QStringLiteral("Events"), {qlonglong(now - 14 * day), uint(2000)}), 4000), this);
    connect(events, &QDBusPendingCallWatcher::finished, this, [this, events, done] {
        events->deleteLater();
        const QDBusMessage reply = events->reply();
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
            // no service here (or it does not answer): the list alone tells what it holds
            m_fromService = false;
            m_seen.clear();
            done();
            return;
        }
        m_fromService = true;
        m_seen.clear();
        const QDBusArgument list = reply.arguments().constFirst().value<QDBusArgument>();
        list.beginArray();
        while (!list.atEnd()) {
            QString path, program, application;
            qlonglong when = 0;
            uint kinds = 0;
            qulonglong operation = 0;
            list.beginStructure();
            list >> path >> when >> kinds >> program >> application >> operation;
            list.endStructure();
            if (!(kinds & 8)) { // (8: a folder)
                m_seen.append({path, when, bool(kinds & 1)});
            }
        }
        list.endArray();
        done();
    });
    auto *days = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(
                                                 serviceCall(QStringLiteral("DayCounts"), {qlonglong(now - 62 * day), int(QDateTime::currentDateTime().offsetFromUtc())}), 4000),
                                             this);
    connect(days, &QDBusPendingCallWatcher::finished, this, [this, days, done] {
        days->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *days;
        m_countsFromService = !reply.isError();
        if (m_countsFromService) {
            m_serviceDays.clear();
            const QVariantMap counts = reply.value();
            for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
                const QDate date = QDate::fromString(it.key(), Qt::ISODate);
                if (date.isValid()) {
                    m_serviceDays.insert(date, it.value().toUInt());
                }
            }
        }
        done();
    });
    auto *again = new QDBusPendingCallWatcher(
        QDBusConnection::systemBus().asyncCall(serviceCall(QStringLiteral("Returns"), {qlonglong(now - 7 * day), uint(2), uint(5)}), 4000), this);
    connect(again, &QDBusPendingCallWatcher::finished, this, [this, again, done] {
        again->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *again;
        m_again.clear();
        if (!reply.isError()) {
            const QVariantMap files = reply.value();
            for (auto it = files.cbegin(); it != files.cend(); ++it) {
                m_again.append({it.key(), it.value().toUInt()});
            }
            std::sort(m_again.begin(), m_again.end(), [](const Again &a, const Again &b) {
                return a.times > b.times;
            });
        }
        done();
    });
}

void NgRecentOverview::askList()
{
    // the entries of the list, each with its day; an operation counts for its files
    m_listSeen.clear();
    m_listDays.clear();
    KIO::ListJob *job = KIO::listDir(QUrl(QStringLiteral("ngrecent:/")), KIO::HideProgressInfo);
    connect(job, &KIO::ListJob::entries, this, [this](KIO::Job *, const KIO::UDSEntryList &list) {
        for (const KIO::UDSEntry &entry : list) {
            if (entry.stringValue(KIO::UDSEntry::UDS_NAME) == QLatin1String(".")) {
                continue;
            }
            const qint64 when = entry.numberValue(KIO::UDSEntry::UDS_ACCESS_TIME, 0) * 1000;
            const QString kind = entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 8);
            const QDate date = QDateTime::fromMSecsSinceEpoch(when).date();
            if (kind == QLatin1String("6")) {
                m_listDays[date] += qMax(1, entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 10).toInt());
                continue;
            }
            const QString path = entry.stringValue(KIO::UDSEntry::UDS_LOCAL_PATH);
            if (path.isEmpty() || entry.isDir()) {
                continue;
            }
            ++m_listDays[date];
            m_listSeen.append({path, when, kind == QLatin1String("0") || kind == QLatin1String("1") || kind == QLatin1String("3")});
        }
    });
    connect(job, &KJob::result, this, [this] {
        if (--m_pending == 0) {
            digest();
        }
    });
}

QString NgRecentOverview::rootOf(const QString &path)
{
    // the project a file belongs to: the nearest folder above it that is a repository; else the folder it is in
    const QString folder = QFileInfo(path).path();
    const auto known = m_roots.constFind(folder);
    if (known != m_roots.constEnd()) {
        return *known;
    }
    const QString home = QDir::homePath();
    QString root = folder;
    for (QString up = folder; up.size() > home.size() && up.startsWith(home + QLatin1Char('/')); up = QFileInfo(up).path()) {
        if (QFileInfo::exists(up + QStringLiteral("/.git"))) {
            root = up;
            break;
        }
    }
    if (m_roots.size() > 4000) {
        m_roots.clear();
    }
    m_roots.insert(folder, root);
    return root;
}

void NgRecentOverview::takeDaysFromList()
{
    // The calendar counts what the list beside it shows, day by day, with the list's filters: the number under a
    // day is what clicking it brings into view. It counted every file the service saw changing that day, by any
    // program (9999+ on a day icons were made by the thousand) while the filters of the list said 1546 (2026-12-04)
    NgRecentView *view = listView();
    if (view != m_daysFrom) {
        if (m_daysFrom) {
            disconnect(m_daysFrom, nullptr, this, nullptr);
        }
        m_daysFrom = view;
        if (view) {
            connect(view, &NgRecentView::shownChanged, this, [this] {
                takeDaysFromList();
                viewport()->update();
            });
            connect(view, &NgRecentView::listUpdated, this, [this] {
                if (isVisible()) {
                    refresh();
                }
            });
        }
    }
    if (view) {
        m_days = view->dayCounts();
    }
}

void NgRecentOverview::digest()
{
    m_watch->ended();
    if (m_countsFromService) {
        m_days = m_serviceDays;
    } else {
        // (no service, or one of before the days were counted: the days of what it told, as far as that goes)
        m_days.clear();
        for (const Seen &seen : std::as_const(m_seen)) {
            ++m_days[QDateTime::fromMSecsSinceEpoch(seen.when).date()];
        }
    }
    // what the list has and the service did not tell: a day counts the larger of the two (the same files, mostly),
    // and its files are those of either. A day the list shows something of is never an empty day here
    for (auto it = m_listDays.cbegin(); it != m_listDays.cend(); ++it) {
        m_days[it.key()] = qMax(m_days.value(it.key()), it.value());
    }
    QSet<QString> known;
    for (const Seen &seen : std::as_const(m_seen)) {
        known.insert(seen.path);
    }
    for (const Seen &seen : std::as_const(m_listSeen)) {
        if (!known.contains(seen.path)) {
            m_seen.append(seen);
        }
    }
    std::sort(m_seen.begin(), m_seen.end(), [](const Seen &a, const Seen &b) {
        return a.when > b.when;
    });
    // what one was working on: the projects of the latest three days, the one touched last first
    m_projects.clear();
    QHash<QString, int> place;
    const QDate today = QDate::currentDate();
    const qint64 from = m_seen.isEmpty() ? 0 : m_seen.constFirst().when - qint64(3) * 24 * 3600 * 1000;
    for (const Seen &seen : std::as_const(m_seen)) {
        if (seen.when < from) {
            break;
        }
        const QString root = rootOf(seen.path);
        auto at = place.constFind(root);
        if (at == place.constEnd()) {
            at = place.insert(root, m_projects.size());
            Project project;
            project.root = root;
            m_projects.append(project);
        }
        Project &project = m_projects[*at];
        ++project.count;
        project.last = qMax(project.last, seen.when);
        if (QDateTime::fromMSecsSinceEpoch(seen.when).date() == today) {
            ++project.today;
        }
        if (project.files.size() < 3) {
            project.files.append({seen.path, seen.path.mid(root.size() + 1), seen.when});
        }
    }
    std::sort(m_projects.begin(), m_projects.end(), [](const Project &a, const Project &b) {
        return a.last > b.last;
    });
    if (m_projects.size() > 3) {
        m_projects.resize(3);
    }
    takeDaysFromList();
    viewport()->update();
}

NgRecentView *NgRecentOverview::listView() const
{
    // the list this panel stands beside: the one on show in this window
    const QList<NgRecentView *> views = window()->findChildren<NgRecentView *>();
    for (NgRecentView *view : views) {
        if (view->isVisible()) {
            return view;
        }
    }
    return nullptr;
}

void NgRecentOverview::act(const Hit &hit)
{
    const QDate today = QDate::currentDate();
    switch (hit.action) {
    case 1:
        m_month = m_month.addMonths(-1);
        break;
    case 2:
        if (m_month.addMonths(1) <= today) {
            m_month = m_month.addMonths(1);
        }
        break;
    case 3:
        m_selected = QDate(m_month.year(), m_month.month(), hit.index);
        // (a day clicked is a day one wants to see: the list goes there at once)
        if (NgRecentView *view = listView()) {
            view->showDay(m_selected);
        }
        break;
    case 5:
        if (hit.index < m_projects.size()) {
            Q_EMIT folderRequested(QUrl::fromLocalFile(m_projects.at(hit.index).root));
        }
        return;
    case 6:
        if (NgRecentView *view = listView(); view && hit.index < m_projects.size()) {
            // (the card of the project the list is narrowed to gives the whole list back)
            const QString root = m_projects.at(hit.index).root;
            view->setFolder(view->folder() == root ? QString() : root);
        }
        break;
    case 8:
        if (hit.index / 100 < m_projects.size() && hit.index % 100 < m_projects.at(hit.index / 100).files.size()) {
            auto *job = new KIO::OpenUrlJob(QUrl::fromLocalFile(m_projects.at(hit.index / 100).files.at(hit.index % 100).path));
            job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, window()));
            job->start();
        }
        return;
    case 7:
        if (hit.index < m_again.size()) {
            Q_EMIT folderRequested(QUrl::fromLocalFile(QFileInfo(m_again.at(hit.index).path).path()));
        }
        return;
    }
    viewport()->update();
}

void NgRecentOverview::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (event->pos().y() < m_head) {
        return; // (the title, which does not scroll: nothing of what is under it)
    }
    const QPoint at = event->pos() + QPoint(0, verticalScrollBar()->value());
    for (const Hit &hit : std::as_const(m_hits)) {
        if (hit.rect.contains(at)) {
            act(hit);
            return;
        }
    }
}

void NgRecentOverview::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint at = event->pos() + QPoint(0, verticalScrollBar()->value());
    int hover = -1;
    for (int i = 0; i < m_hits.size() && event->pos().y() >= m_head; ++i) {
        if (m_hits.at(i).rect.contains(at)) {
            hover = i;
            break;
        }
    }
    if (hover != m_hover) {
        m_hover = hover;
        viewport()->setCursor(hover >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        viewport()->update();
    }
}

void NgRecentOverview::leaveEvent(QEvent *)
{
    if (m_hover != -1) {
        m_hover = -1;
        viewport()->update();
    }
}

void NgRecentOverview::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setRange(0, qMax(0, m_height - viewport()->height()));
}

void NgRecentOverview::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const QPalette pal = palette();
    const bool dark = ngIsDark(pal);
    const QColor ink = pal.color(QPalette::WindowText);
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor quiet = faded(ink, 0.66);
    // (what is written on the accent: white or nearly black, whichever reads; the palette's own colour for that is
    // made for selections in a view and can be a tint of the accent itself)
    const QColor onAccent = accent.lightnessF() < 0.62 ? QColor(Qt::white) : QColor(0x16, 0x18, 0x1d);
    // (the same veil as the cards of the list beside: white, more of it on a light desktop. See NgRecentView::paintEntry)
    // The panel is itself a veil on the window, so the same white on it reads whiter than on the list: less of it here.
    const QColor sheetColour = dark ? faded(QColor(255, 255, 255), 0.075) : faded(QColor(255, 255, 255), 0.40);
    const QLocale locale;
    const QDate today = QDate::currentDate();
    // text on the panel's glass gets the shadow the sidebar's text has there (a bright window behind the glass left
    // light text unreadable); what is written on the accent or on a chip of its own colour needs none
    const bool halo = ngSidebarHalo() || ngTextHalo();
    const auto text = [&](const QRectF &rect, int flags, const QString &string) {
        if (halo) {
            // (a dimmed label solid and well shaded: see-through, it vanished over a white window behind the glass)
            painter.setPen(ngHaloInk(painter.pen().color(), QApplication::palette()));
            ngPaintTextHalo(
                &painter,
                painter.pen().color(),
                [&](const QPointF &offset) {
                    painter.drawText(rect.translated(offset), flags, string);
                },
                0.85);
        }
        painter.drawText(rect, flags, string);
    };
    const int hoverBefore = m_hover;
    const Hit hovered = hoverBefore >= 0 && hoverBefore < m_hits.size() ? m_hits.at(hoverBefore) : Hit();
    m_hits.clear();

    const QFont base = font();
    QFont bold = base;
    bold.setWeight(QFont::DemiBold);
    QFont small = base;
    small.setPointSizeF(base.pointSizeF() * 0.9);
    QFont tiny = base;
    tiny.setPointSizeF(base.pointSizeF() * 0.76);
    QFont title = base;
    title.setPointSizeF(base.pointSizeF() * 1.4);
    title.setWeight(QFont::Bold);
    const QFontMetrics fm(base), boldFm(bold), smallFm(small), tinyFm(tiny), titleFm(title);
    const int pad = 14, inner = 13;
    // (the scroll bar, when there is one, already stands between the cards and the panel's edge: beside it only a little
    // room more, so that the cards are as far from the right edge as from the left)
    const int padRight = verticalScrollBar()->isVisible() ? qMax(3, pad - verticalScrollBar()->width()) : pad;
    const int x0 = pad, width = viewport()->width() - pad - padRight;
    // the title stays where it is while the rest scrolls under it and is cut at its lower edge: what scrolled went
    // on up beside the window's buttons, over the top of the panel
    const int headHeight = 14 + titleFm.height() + 10;
    m_head = headHeight;
    int y = headHeight;
    painter.save();
    painter.setClipRect(QRect(0, headHeight, viewport()->width(), viewport()->height() - headHeight));
    painter.translate(0, -verticalScrollBar()->value());

    const auto sheet = [&](int top, int height) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(sheetColour);
        painter.drawRoundedRect(QRectF(x0, top, width, height), 12, 12);
    };
    const auto isHovered = [&](int action, int index) {
        return hovered.action == action && hovered.index == index;
    };
    // a button: filled in the accent when it is the thing to do, a quiet sheet otherwise
    const auto button = [&](const QRect &rect, const QString &label, bool primary, int action, int index) {
        const bool over = isHovered(action, index);
        painter.setPen(Qt::NoPen);
        painter.setBrush(primary ? (over ? accent.lighter(112) : accent) : faded(ink, (dark ? 0.10 : 0.07) + (over ? 0.06 : 0)));
        painter.drawRoundedRect(QRectF(rect), 9, 9);
        painter.setFont(primary ? bold : base);
        painter.setPen(primary ? onAccent : ink);
        if (primary) {
            painter.drawText(rect, Qt::AlignCenter, QFontMetrics(painter.font()).elidedText(label, Qt::ElideRight, rect.width() - 12));
        } else {
            text(rect, Qt::AlignCenter, QFontMetrics(painter.font()).elidedText(label, Qt::ElideRight, rect.width() - 12));
        }
        m_hits.append({rect, action, index});
    };
    const auto heading = [&](const QString &title) {
        painter.setFont(bold);
        painter.setPen(quiet);
        text(QRect(x0 + 2, y, width, boldFm.height()), Qt::AlignLeft | Qt::AlignVCenter, title);
        y += boldFm.height() + 7;
    };

    // ---- the month: each day as full of colour as it is of changes, with how many under its number
    {
        const int gap = 5;
        const int cell = (width - 2 * inner - 6 * gap) / 7;
        const int cellHeight = qMax(38, int(cell * 0.94));
        const int navHeight = qMax(30, fm.height() + 12);
        const int first = int(locale.firstDayOfWeek());
        const int lead = (m_month.dayOfWeek() - first + 7) % 7;
        const int daysInMonth = m_month.daysInMonth();
        const int weeks = (lead + daysInMonth + 6) / 7;
        const int height = inner + navHeight + 8 + smallFm.height() + 6 + weeks * (cellHeight + gap) - gap + inner;
        sheet(y, height);
        int yy = y + inner;
        const bool canGoOn = m_month.addMonths(1) <= today;
        const QRect before(x0 + inner, yy, navHeight, navHeight), after(x0 + width - inner - navHeight, yy, navHeight, navHeight);
        for (int side = 0; side < 2; ++side) {
            const QRect &rect = side == 0 ? before : after;
            const bool enabled = side == 0 || canGoOn;
            painter.setPen(Qt::NoPen);
            painter.setBrush(faded(ink, (dark ? 0.09 : 0.06) + (enabled && isHovered(side + 1, 0) ? 0.07 : 0)));
            painter.drawRoundedRect(QRectF(rect), 8, 8);
            QPainterPath arrow;
            const QPointF c = QRectF(rect).center();
            const qreal d = side == 0 ? -1 : 1;
            arrow.moveTo(c.x() - 2.5 * d, c.y() - 5);
            arrow.lineTo(c.x() + 2.5 * d, c.y());
            arrow.lineTo(c.x() - 2.5 * d, c.y() + 5);
            painter.setPen(QPen(faded(ink, enabled ? 0.9 : 0.3), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(arrow);
            if (enabled) {
                m_hits.append({rect, side + 1, 0});
            }
        }
        painter.setFont(bold);
        painter.setPen(ink);
        text(QRect(x0, yy, width, navHeight), Qt::AlignCenter, capitalised(locale.standaloneMonthName(m_month.month()) + QLatin1Char(' ') + locale.toString(m_month, QStringLiteral("yyyy"))));
        yy += navHeight + 8;
        painter.setFont(small);
        painter.setPen(quiet);
        for (int column = 0; column < 7; ++column) {
            const int weekday = (first - 1 + column) % 7 + 1;
            text(QRect(x0 + inner + column * (cell + gap), yy, cell, smallFm.height()), Qt::AlignCenter,
                             locale.dayName(weekday, QLocale::NarrowFormat).toUpper());
        }
        yy += smallFm.height() + 6;
        uint most = 1;
        for (auto it = m_days.cbegin(); it != m_days.cend(); ++it) {
            most = qMax(most, it.value());
        }
        for (int day = 1; day <= daysInMonth; ++day) {
            const QDate date(m_month.year(), m_month.month(), day);
            const int slot = lead + day - 1;
            const QRect rect(x0 + inner + (slot % 7) * (cell + gap), yy + (slot / 7) * (cellHeight + gap), cell, cellHeight);
            const uint count = m_days.value(date);
            const bool future = date > today;
            const qreal strength = count ? 0.16 + 0.74 * (qreal(count) / most) : 0;
            painter.setPen(Qt::NoPen);
            painter.setBrush(count ? faded(accent, strength) : faded(ink, dark ? 0.05 : 0.035));
            painter.drawRoundedRect(QRectF(rect), 8, 8);
            if (date == m_selected || date == today || (count && isHovered(3, day))) {
                // the day chosen: a ring in the colour of the text; today: an amber one
                painter.setPen(QPen(date == m_selected ? ink : date == today ? QColor(0xf2, 0xb4, 0x5c) : faded(ink, 0.4), date == m_selected ? 2 : 1.6));
                painter.setBrush(Qt::NoBrush);
                painter.drawRoundedRect(QRectF(rect).adjusted(1, 1, -1, -1), 7, 7);
            }
            const QColor number = future ? faded(ink, 0.35) : !count ? faded(ink, 0.55) : strength > 0.62 ? onAccent : ink;
            painter.setFont(bold);
            painter.setPen(number);
            if (count) {
                const bool onColour = strength > 0.62; // (on a day full of the accent: written on the accent, no shadow)
                if (onColour) {
                    painter.drawText(QRect(rect.left(), rect.top() + 3, rect.width(), rect.height() / 2), Qt::AlignHCenter | Qt::AlignBottom, QString::number(day));
                } else {
                    text(QRect(rect.left(), rect.top() + 3, rect.width(), rect.height() / 2), Qt::AlignHCenter | Qt::AlignBottom, QString::number(day));
                }
                painter.setFont(tiny);
                painter.setPen(strength > 0.62 ? faded(onAccent, 0.9) : faded(ink, 0.75));
                const QRect under(rect.left(), rect.center().y() + 1, rect.width(), rect.height() / 2 - 2);
                const QString number = count > 9999 ? QStringLiteral("9999+") : QString::number(count);
                if (onColour) {
                    painter.drawText(under, Qt::AlignHCenter | Qt::AlignTop, number);
                } else {
                    text(under, Qt::AlignHCenter | Qt::AlignTop, number);
                }
            } else {
                text(rect, Qt::AlignCenter, QString::number(day));
            }
            if (count) { // (a day nothing happened on is not a place to go to: its number is fainter, no click)
                m_hits.append({rect, 3, day});
            }
        }
        y += height + 12;
    }

    // ---- the day chosen: how much it holds and what of
    {
        const uint count = m_days.value(m_selected);
        // (what the service told one by one reaches back as far as its oldest entry: an earlier day has its number only)
        int told = 0, created = 0;
        QHash<QString, int> where;
        for (const Seen &seen : std::as_const(m_seen)) {
            if (QDateTime::fromMSecsSinceEpoch(seen.when).date() == m_selected) {
                ++told;
                created += seen.created ? 1 : 0;
                ++where[rootOf(seen.path)];
            }
        }
        QStringList lines;
        // (with the list beside it the day says what the list shows: the service's own tale of the day may hold far
        // more, what other programs did)
        if (count == 0 && (told == 0 || m_daysFrom)) {
            lines << ngTr("Nothing in the list for this day.", "Niente in lista per questo giorno.");
        } else {
            const uint files = m_daysFrom ? count : qMax(count, uint(told));
            // (each file counts on the day of its latest change, as in the list)
            lines << (ngTrn(files, "%1 file changed", "%1 files changed", "%1 file modificato", "%1 file modificati").arg(locale.toString(files)));
            if (told > 0 && (m_daysFrom ? uint(told) == count : uint(told) >= count)) {
                lines << ngTr("%1 new, %2 modified", "%1 nuovi, %2 modificati").arg(locale.toString(created), locale.toString(told - created));
            }
            if (!where.isEmpty()) {
                QList<std::pair<int, QString>> most;
                for (auto it = where.cbegin(); it != where.cend(); ++it) {
                    most.append({it.value(), QFileInfo(it.key()).fileName()});
                }
                std::sort(most.begin(), most.end(), [](const auto &a, const auto &b) {
                    return a.first > b.first;
                });
                lines << (most.size() > 1 ? ngTr("Mostly in %1 and %2", "Soprattutto in %1 e %2").arg(most.at(0).second, most.at(1).second)
                                          : ngTr("In %1", "In %1").arg(most.at(0).second));
            }
        }
        // (no button to go there: a click on the day already took the list to it)
        const int height = inner + boldFm.height() + 6 + lines.size() * (smallFm.height() + 3) - 3 + inner;
        sheet(y, height);
        int yy = y + inner;
        painter.setFont(bold);
        painter.setPen(ink);
        const int ago = m_selected.daysTo(today);
        text(QRect(x0 + inner, yy, width - 2 * inner, boldFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                         ago == 0 ? ngTr("Today", "Oggi") : ago == 1 ? ngTr("Yesterday", "Ieri") : capitalised(locale.toString(m_selected, QStringLiteral("dddd d MMMM"))));
        yy += boldFm.height() + 6;
        painter.setFont(small);
        painter.setPen(quiet);
        for (const QString &line : std::as_const(lines)) {
            text(QRect(x0 + inner, yy, width - 2 * inner, smallFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                             smallFm.elidedText(line, Qt::ElideRight, width - 2 * inner));
            yy += smallFm.height() + 3;
        }
        y += height + 16;
    }

    // ---- what one was working on. A card is the thing to click: it narrows the list to its project (and stays lit
    // while it does; a second click gives the whole list back). Its files are rows that open; the folder opens from
    // the mark that comes with the pointer
    if (!m_projects.isEmpty()) {
        heading(ngTr("You were working on", "Stavi lavorando su"));
        NgRecentView *list = listView();
        const QString narrowed = list ? list->folder() : QString();
        if (list && list != m_watched) {
            m_watched = list;
            connect(list, &NgRecentView::folderChanged, viewport(), qOverload<>(&QWidget::update));
        }
        for (int i = 0; i < m_projects.size(); ++i) {
            const Project &project = m_projects.at(i);
            const int headHeight = qMax(54, boldFm.height() + smallFm.height() + 22);
            const int rowHeight = qMax(34, smallFm.height() + 16);
            const int height = headHeight + project.files.size() * rowHeight + 8;
            const QRect card(x0, y, width, height);
            const bool on = !narrowed.isEmpty() && narrowed == project.root;
            const bool over = (hovered.action == 5 || hovered.action == 6) ? hovered.index == i : hovered.action == 8 && hovered.index / 100 == i;
            painter.setPen(on ? QPen(accent, 2) : over ? QPen(faded(ink, 0.22), 1) : Qt::NoPen);
            painter.setBrush(on ? faded(accent, dark ? 0.22 : 0.16) : over ? faded(QColor(255, 255, 255), sheetColour.alphaF() + (dark ? 0.05 : 0.22)) : sheetColour);
            painter.drawRoundedRect(QRectF(card).adjusted(on ? 1 : 0.5, on ? 1 : 0.5, on ? -1 : -0.5, on ? -1 : -0.5), 12, 12);

            // the head: a folder on its tile, the name, how much of it today and where; the time, or the mark that
            // opens the folder while the pointer is on the card
            const QRectF tile(x0 + inner, y + (headHeight - 36) / 2.0, 36, 36);
            painter.setPen(Qt::NoPen);
            painter.setBrush(faded(accent, dark ? 0.24 : 0.16));
            painter.drawRoundedRect(tile, 9, 9);
            {
                const QColor glyph = dark ? accent.lighter(150) : accent.darker(115);
                const qreal u = 20.0 / 18.0;
                const QPointF o(tile.center().x() - 10, tile.center().y() - 10);
                QPainterPath folder;
                folder.moveTo(o.x() + 2.5 * u, o.y() + 5.5 * u);
                folder.lineTo(o.x() + 2.5 * u, o.y() + 13.7 * u);
                folder.lineTo(o.x() + 15.5 * u, o.y() + 13.7 * u);
                folder.lineTo(o.x() + 15.5 * u, o.y() + 6.3 * u);
                folder.lineTo(o.x() + 8.3 * u, o.y() + 6.3 * u);
                folder.lineTo(o.x() + 6.7 * u, o.y() + 4.5 * u);
                folder.lineTo(o.x() + 2.5 * u, o.y() + 4.5 * u);
                folder.closeSubpath();
                painter.setPen(QPen(glyph, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(folder);
            }
            const QDateTime last = QDateTime::fromMSecsSinceEpoch(project.last);
            const QString when = last.date() == today ? locale.toString(last.time(), QStringLiteral("HH:mm")) : locale.toString(last.date(), QStringLiteral("d MMM"));
            const QString count = project.today > 0 ? (ngTrn(project.today, "%1 file today", "%1 files today", "%1 file oggi", "%1 file oggi").arg(locale.toString(project.today)))
                                                    : (ngTrn(project.count, "%1 file", "%1 files", "%1 file", "%1 file").arg(locale.toString(project.count)));
            const int mark = 34; // the square of the mark that opens the folder
            const int right = over ? mark + 4 : boldFm.horizontalAdvance(when) + 10;
            const int textLeft = int(tile.right()) + 11;
            const int textWidth = x0 + width - inner - right - textLeft;
            const int textTop = y + (headHeight - boldFm.height() - 1 - smallFm.height()) / 2;
            QString name = QFileInfo(project.root).fileName();
            if (project.root == QDir::homePath()) {
                name = ngTr("Home", "Home");
            }
            painter.setFont(bold);
            painter.setPen(ink);
            text(QRect(textLeft, textTop, textWidth, boldFm.height()), Qt::AlignLeft | Qt::AlignVCenter, boldFm.elidedText(name, Qt::ElideMiddle, textWidth));
            painter.setFont(small);
            painter.setPen(quiet);
            text(QRect(textLeft, textTop + boldFm.height() + 1, textWidth, smallFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                             smallFm.elidedText(count + QStringLiteral(" · ") + homed(QFileInfo(project.root).path()), Qt::ElideMiddle, textWidth));
            QList<Hit> inside; // (what is in the card is asked before the card itself)
            if (over) {
                const QRect open(x0 + width - inner - mark + 4, y + (headHeight - mark) / 2, mark, mark);
                const bool onMark = hovered.action == 5 && hovered.index == i;
                painter.setPen(Qt::NoPen);
                painter.setBrush(faded(ink, onMark ? 0.20 : 0.10));
                painter.drawRoundedRect(QRectF(open), 9, 9);
                // (a sheet with an arrow leaving it: "open this elsewhere")
                const QPointF c = QRectF(open).center();
                QPainterPath out;
                out.moveTo(c.x() - 1.5, c.y() - 5.5);
                out.lineTo(c.x() - 5.5, c.y() - 5.5);
                out.lineTo(c.x() - 5.5, c.y() + 5.5);
                out.lineTo(c.x() + 5.5, c.y() + 5.5);
                out.lineTo(c.x() + 5.5, c.y() + 1.5);
                out.moveTo(c.x() + 1.5, c.y() - 6);
                out.lineTo(c.x() + 6, c.y() - 6);
                out.lineTo(c.x() + 6, c.y() - 1.5);
                out.moveTo(c.x() + 6, c.y() - 6);
                out.lineTo(c.x() - 0.5, c.y() + 0.5);
                painter.setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(out);
                inside.append({open, 5, i});
            } else {
                painter.setFont(bold);
                painter.setPen(faded(ink, 0.86));
                text(QRect(x0 + inner, y, width - 2 * inner, headHeight), Qt::AlignRight | Qt::AlignVCenter, when);
            }

            // its latest files: the kind in its colour, the name, when; each opens
            int yy = y + headHeight;
            for (int f = 0; f < project.files.size(); ++f) {
                const ProjectFile &file = project.files.at(f);
                const QRect row(x0 + 6, yy, width - 12, rowHeight);
                if (hovered.action == 8 && hovered.index == i * 100 + f) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(faded(ink, dark ? 0.10 : 0.07));
                    painter.drawRoundedRect(QRectF(row), 8, 8);
                }
                const QFileInfo info(file.path);
                const QColor tint = ngCategoryTint(ngKindFor(info.fileName(), false).category);
                const QString ending = info.suffix().isEmpty() ? QStringLiteral("·") : info.suffix().left(4).toUpper();
                const QRectF chip(row.left() + 8, row.center().y() - 9, 36, 18);
                painter.setPen(Qt::NoPen);
                painter.setBrush(faded(tint, dark ? 0.30 : 0.20));
                painter.drawRoundedRect(chip, 5, 5);
                painter.setFont(tiny);
                painter.setPen(dark ? tint.lighter(165) : tint.darker(150));
                painter.drawText(chip, Qt::AlignCenter, ending);
                const QDateTime changed = QDateTime::fromMSecsSinceEpoch(file.when);
                const QString time = changed.date() == today ? locale.toString(changed.time(), QStringLiteral("HH:mm")) : locale.toString(changed.date(), QStringLiteral("d MMM"));
                const int timeWidth = smallFm.horizontalAdvance(time) + 8;
                const int nameLeft = int(chip.right()) + 9;
                const int nameWidth = row.right() - 8 - timeWidth - nameLeft;
                painter.setFont(small);
                painter.setPen(faded(ink, 0.92));
                text(QRect(nameLeft, row.top(), nameWidth, row.height()), Qt::AlignLeft | Qt::AlignVCenter, smallFm.elidedText(file.shown, Qt::ElideMiddle, nameWidth));
                painter.setPen(quiet);
                text(QRect(row.left(), row.top(), row.width() - 8, row.height()), Qt::AlignRight | Qt::AlignVCenter, time);
                inside.append({row, 8, i * 100 + f});
                yy += rowHeight;
            }
            m_hits.append(inside);
            m_hits.append({card, 6, i});
            y += height + 8;
        }
        y += 8;
    }

    // ---- the files one came back to most often (the service counts: without it there is nothing to say)
    if (!m_again.isEmpty()) {
        heading(ngTr("The files you came back to most, in 7 days", "I file su cui sei tornato più volte, in 7 giorni"));
        const int rowHeight = boldFm.height() + smallFm.height() + 11;
        const int height = 6 + m_again.size() * rowHeight + 6;
        sheet(y, height);
        int yy = y + 6;
        for (int i = 0; i < m_again.size(); ++i) {
            const Again &again = m_again.at(i);
            const QRect row(x0 + 4, yy, width - 8, rowHeight);
            if (isHovered(7, i)) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(faded(ink, dark ? 0.07 : 0.05));
                painter.drawRoundedRect(QRectF(row), 8, 8);
            }
            const QString times = ngTrn(again.times, "%1 time", "%1 times", "%1 volta", "%1 volte").arg(locale.toString(again.times));
            const int right = fm.horizontalAdvance(times) + 12;
            const QFileInfo info(again.path);
            painter.setFont(bold);
            painter.setPen(ink);
            text(QRect(x0 + inner, yy + 4, width - 2 * inner - right, boldFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                             boldFm.elidedText(info.fileName(), Qt::ElideMiddle, width - 2 * inner - right));
            painter.setFont(small);
            painter.setPen(quiet);
            text(QRect(x0 + inner, yy + 4 + boldFm.height() + 1, width - 2 * inner - right, smallFm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                             smallFm.elidedText(homed(info.path()), Qt::ElideMiddle, width - 2 * inner - right));
            painter.setFont(base);
            painter.setPen(faded(ink, 0.84));
            text(QRect(x0 + inner, yy, width - 2 * inner, rowHeight), Qt::AlignRight | Qt::AlignVCenter, times);
            m_hits.append({row, 7, i});
            yy += rowHeight;
        }
        y += height + 14;
    }

    if (!m_fromService && m_pending == 0) {
        // where the figures come from the list alone, said: they are fewer, and nothing counts how often a file was worked on
        painter.setFont(small);
        painter.setPen(quiet);
        const QString note = ngTr("These figures come from the list. With the real-time service (ng-fsevents) the calendar counts every file of two weeks and says "
                                  "which ones you came back to most.",
                                  "Queste cifre vengono dalla lista. Con il servizio in tempo reale (ng-fsevents) il calendario conta ogni file di due settimane "
                                  "e dice su quali sei tornato più volte.");
        const QRect box = smallFm.boundingRect(QRect(x0 + 2, y, width - 4, 1000), Qt::TextWordWrap, note);
        text(box, Qt::TextWordWrap, note);
        y += box.height() + 10;
    }

    painter.restore();
    // ---- the title, and how much happened today
    painter.setFont(title);
    painter.setPen(ink);
    text(QRect(x0 + 2, 14, width, titleFm.height()), Qt::AlignLeft | Qt::AlignVCenter, ngTr("Recent", "Recenti"));
    if (const uint count = m_days.value(today)) {
        painter.setFont(small);
        painter.setPen(quiet);
        text(QRect(x0, 14, width - 2, titleFm.height()), Qt::AlignRight | Qt::AlignVCenter,
                         ngTrn(count, "%1 change today", "%1 changes today", "%1 modifica oggi", "%1 modifiche oggi").arg(locale.toString(count)));
    }

    y += 6;
    if (y != m_height) {
        m_height = y;
        verticalScrollBar()->setPageStep(viewport()->height());
        verticalScrollBar()->setRange(0, qMax(0, m_height - viewport()->height()));
    }
    // (the things under the pointer are found again by place: the list of them was made anew)
    m_hover = -1;
    for (int i = 0; i < m_hits.size(); ++i) {
        if (m_hits.at(i).action == hovered.action && m_hits.at(i).index == hovered.index && hovered.action != 0) {
            m_hover = i;
            break;
        }
    }
}

#include "moc_ngrecentoverview.cpp"
