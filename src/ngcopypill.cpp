/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "ngcopypill.h"

#include "kitemviews/kitemlistwidget.h"

#include <KColorScheme>
#include <KIO/Global>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QEnterEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStandardPaths>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

namespace
{
const QString ngJobsService = QStringLiteral("org.kde.plasmashell");
const QString ngJobsPath = QStringLiteral("/org/kde/ng/Jobs");
const QString ngJobsInterface = QStringLiteral("org.kde.ng.Jobs");
const QString ngShownName = QStringLiteral("org.kde.ng.JobsShown");

// the accent as Plasma's panel and the notifications draw it: the colour of a button under the pointer
QColor ngAccent()
{
    return KColorScheme(QPalette::Active, KColorScheme::Button).decoration(KColorScheme::HoverColor).color();
}

// a place as people call it: the device of a phone, the host of a server, the folder of a local file
QString ngPlaceOf(const QString &text, bool isFolder)
{
    if (text.isEmpty()) {
        return {};
    }
    const QUrl url = text.contains(QLatin1String(":/")) ? QUrl(text) : QUrl::fromLocalFile(text);
    if (url.scheme() == QLatin1String("desktop")) {
        return QFileInfo(QStandardPaths::writableLocation(QStandardPaths::DesktopLocation)).fileName();
    }
    if (url.isLocalFile()) {
        QString path = url.toLocalFile();
        while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) {
            path.chop(1);
        }
        if (!isFolder) {
            path = path.left(path.lastIndexOf(QLatin1Char('/')));
        }
        return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
    }
    if (!url.host().isEmpty()) {
        return url.host();
    }
    return url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts).value(0);
}

QString ngFileName(const QString &text)
{
    QString t = text;
    while (t.endsWith(QLatin1Char('/'))) {
        t.chop(1);
    }
    return QUrl::fromPercentEncoding(t.mid(t.lastIndexOf(QLatin1Char('/')) + 1).toUtf8());
}

QString ngTimeLeft(const NgCopyJobs::Job &job)
{
    if (job.speed <= 0 || job.totalBytes <= 0) {
        return {};
    }
    const qint64 s = qMax<qint64>(0, (job.totalBytes - job.bytes) / job.speed);
    return s < 60 ? ngTr("%1 s", "%1 s").arg(qMax<qint64>(1, s))
        : s < 3600 ? ngTr("%1 min", "%1 min").arg((s + 59) / 60)
                   : ngTr("%1 h %2 min", "%1 h %2 min").arg(s / 3600).arg((s % 3600) / 60);
}

// (the first word of the job's name: "Copying", "Copia in corso" -> "Copia")
QString ngShortName(const QString &summary)
{
    return summary.section(QLatin1Char(' '), 0, 0);
}

void ngDrawRing(QPainter &painter, const QRectF &ring, int percent, const QColor &ink, const QColor &accent)
{
    QColor track = ink;
    track.setAlphaF(0.2);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(track, 2.5));
    painter.drawEllipse(ring);
    if (percent > 0) {
        painter.setPen(QPen(accent, 2.5, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(ring, 90 * 16, -qRound(3.6 * qBound(0, percent, 100) * 16));
    }
}
}

// ---------------------------------------------------------------------------------------------------------------------

NgCopyJobs *NgCopyJobs::self()
{
    static NgCopyJobs *jobs = new NgCopyJobs(qApp);
    return jobs;
}

NgCopyJobs::NgCopyJobs(QObject *parent)
    : QObject(parent)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(ngJobsService, ngJobsPath, ngJobsInterface, QStringLiteral("Changed"), this, SLOT(onChanged(QString)));
    // (Plasma started again: ask for the list again)
    auto *watcher = new QDBusServiceWatcher(ngJobsService, bus, QDBusServiceWatcher::WatchForRegistration, this);
    connect(watcher, &QDBusServiceWatcher::serviceRegistered, this, &NgCopyJobs::fetch);
    fetch();
}

void NgCopyJobs::fetch()
{
    QDBusMessage message = QDBusMessage::createMethodCall(ngJobsService, ngJobsPath, ngJobsInterface, QStringLiteral("Jobs"));
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *call) {
        const QDBusPendingReply<QString> reply = *call;
        if (!reply.isError()) {
            onChanged(reply.value());
        }
        call->deleteLater();
    });
}

void NgCopyJobs::onChanged(const QString &json)
{
    QList<Job> jobs;
    const QJsonArray list = QJsonDocument::fromJson(json.toUtf8()).array();
    for (const QJsonValue &value : list) {
        const QJsonObject o = value.toObject();
        Job job;
        job.id = o.value(QLatin1String("id")).toString();
        job.summary = o.value(QLatin1String("summary")).toString();
        job.file = o.value(QLatin1String("file")).toString();
        job.dest = o.value(QLatin1String("dest")).toString();
        // only work on files: the jobs of other kinds (an update, a phone's sync) stay in the panel
        if (job.dest.isEmpty() && !job.file.contains(QLatin1String(":/")) && !job.file.startsWith(QLatin1Char('/'))) {
            continue;
        }
        job.percent = o.value(QLatin1String("percent")).toInt();
        job.paused = o.value(QLatin1String("paused")).toBool();
        job.suspendable = o.value(QLatin1String("suspendable")).toBool();
        job.killable = o.value(QLatin1String("killable")).toBool();
        job.files = o.value(QLatin1String("files")).toInteger();
        job.totalFiles = o.value(QLatin1String("totalFiles")).toInteger();
        job.bytes = o.value(QLatin1String("bytes")).toInteger();
        job.totalBytes = o.value(QLatin1String("totalBytes")).toInteger();
        job.speed = o.value(QLatin1String("speed")).toInteger();
        jobs.append(job);
    }
    QHash<QString, QList<qint64>> speeds;
    for (const Job &job : std::as_const(jobs)) {
        QList<qint64> seen = m_speeds.value(job.id);
        if (job.speed > 0 && !job.paused) {
            seen.append(job.speed);
            if (seen.size() > 120) {
                seen.removeFirst();
            }
        }
        speeds.insert(job.id, seen);
    }
    m_speeds = speeds;
    m_jobs = jobs;
    Q_EMIT changed();
}

void NgCopyJobs::call(const QString &method, const QString &id)
{
    QDBusMessage message = QDBusMessage::createMethodCall(ngJobsService, ngJobsPath, ngJobsInterface, method);
    message << id;
    QDBusConnection::sessionBus().asyncCall(message);
}

void NgCopyJobs::restore(const QString &id)
{
    call(QStringLiteral("Restore"), id);
}

void NgCopyJobs::suspend(const QString &id)
{
    call(QStringLiteral("Suspend"), id);
}

void NgCopyJobs::resume(const QString &id)
{
    call(QStringLiteral("Resume"), id);
}

void NgCopyJobs::cancel(const QString &id)
{
    call(QStringLiteral("Cancel"), id);
}

void NgCopyJobs::addViewer()
{
    if (m_viewers++ == 0) {
        // (queued: every Dolphin NG holds it in turn, the name stays taken while one of them runs)
        QDBusConnection::sessionBus().interface()->registerService(ngShownName,
                                                                   QDBusConnectionInterface::QueueService,
                                                                   QDBusConnectionInterface::AllowReplacement);
    }
}

void NgCopyJobs::removeViewer()
{
    if (--m_viewers == 0) {
        QDBusConnection::sessionBus().interface()->unregisterService(ngShownName);
    }
}

// ---------------------------------------------------------------------------------------------------------------------

namespace
{
// the speeds of a job so far, as a band: the curve runs as far as the job has come
class NgSpeedBand : public QWidget
{
public:
    explicit NgSpeedBand(QWidget *parent)
        : QWidget(parent)
    {
        setFixedHeight(44);
    }
    void set(const QList<qint64> &speeds, int percent)
    {
        m_speeds = speeds;
        m_percent = percent;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(box, 9, 9);
        painter.setClipPath(clip);
        QColor ground = palette().color(QPalette::WindowText);
        ground.setAlphaF(0.06);
        painter.fillPath(clip, ground);
        if (m_speeds.size() < 2) {
            return;
        }
        const QColor accent = ngAccent();
        qint64 top = 1;
        for (qint64 s : std::as_const(m_speeds)) {
            top = qMax(top, s);
        }
        const qreal right = box.width() * qBound(2, m_percent, 100) / 100.0;
        const qreal h = box.height();
        QPainterPath line;
        for (int i = 0; i < m_speeds.size(); ++i) {
            const QPointF p(box.left() + right * i / (m_speeds.size() - 1), box.top() + h - m_speeds.at(i) / (top * 1.4) * h);
            i == 0 ? line.moveTo(p) : line.lineTo(p);
        }
        QPainterPath area = line;
        area.lineTo(box.left() + right, box.bottom());
        area.lineTo(box.left(), box.bottom());
        area.closeSubpath();
        QColor fill = accent;
        fill.setAlphaF(0.3);
        painter.fillPath(area, fill);
        painter.setPen(QPen(accent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(line);
    }

private:
    QList<qint64> m_speeds;
    int m_percent = 0;
};
}

/**
 * dolphin-ng: the card under the pill: each job (at most three) with where from and where to, how far, its speed so
 * far, pause and cancel. A window of its own beside the pill, open while the pointer is on one of the two.
 */
class NgCopyCard : public QWidget
{
public:
    explicit NgCopyCard(QWidget *pill)
        : QWidget(pill, Qt::ToolTip | Qt::FramelessWindowHint)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_Hover);
        setFixedWidth(340);
        m_layout = new QVBoxLayout(this);
        m_layout->setContentsMargins(14, 14, 14, 12);
        m_layout->setSpacing(10);
        connect(NgCopyJobs::self(), &NgCopyJobs::changed, this, &NgCopyCard::refresh);
        refresh();
    }

    std::function<void(bool)> hovered;

    void refresh()
    {
        const auto jobs = NgCopyJobs::self()->jobs().mid(0, 3);
        QString shape;
        for (const auto &job : jobs) {
            shape += job.id + (job.paused ? QLatin1Char('p') : QLatin1Char('r')) + (job.suspendable ? QLatin1Char('s') : QLatin1Char('-'))
                + (job.killable ? QLatin1Char('k') : QLatin1Char('-')) + QLatin1Char('\n');
        }
        if (shape != m_shape) {
            m_shape = shape;
            rebuild(jobs);
        }
        for (int i = 0; i < jobs.size() && i < m_rows.size(); ++i) {
            const auto &job = jobs.at(i);
            Row &row = m_rows[i];
            const QString from = ngPlaceOf(job.file, false);
            const QString to = ngPlaceOf(job.dest, job.totalFiles != 1);
            row.title->setText(from.isEmpty() || to.isEmpty() ? (from.isEmpty() ? to : from) : from + QStringLiteral(" → ") + to);
            if (row.title->text().isEmpty()) {
                row.title->setText(job.summary);
            }
            QStringList detail;
            if (job.totalFiles > 1) {
                detail << ngTr("%1 of %2", "%1 di %2").arg(QLocale().toString(job.files), QLocale().toString(job.totalFiles));
            } else if (!job.file.isEmpty()) {
                detail << ngFileName(job.file);
            }
            if (job.paused) {
                detail << ngTr("paused", "in pausa");
            } else {
                if (job.speed > 0) {
                    detail << ngTr("%1/s", "%1/s").arg(KIO::convertSize(job.speed));
                }
                const QString left = ngTimeLeft(job);
                if (!left.isEmpty()) {
                    detail << left;
                }
            }
            row.detail->setText(detail.join(QStringLiteral(" · ")));
            row.percent->setText(ngTr("%1%", "%1%").arg(job.percent));
            row.band->set(NgCopyJobs::self()->speeds(job.id), job.percent);
            if (row.pause) {
                row.pause->setIcon(QIcon::fromTheme(job.paused ? QStringLiteral("media-playback-start") : QStringLiteral("media-playback-pause")));
                row.pause->setToolTip(job.paused ? ngTr("Resume", "Riprendi") : ngTr("Pause", "Pausa"));
            }
        }
        adjustSize();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QColor ground = palette().color(QPalette::Window);
        ground.setAlphaF(0.97);
        QColor edge = palette().color(QPalette::WindowText);
        edge.setAlphaF(0.12);
        painter.setPen(QPen(edge, 1));
        painter.setBrush(ground);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
    }
    void enterEvent(QEnterEvent *) override
    {
        if (hovered) {
            hovered(true);
        }
    }
    void leaveEvent(QEvent *) override
    {
        if (hovered) {
            hovered(false);
        }
    }

private:
    struct Row {
        QLabel *title = nullptr;
        QLabel *detail = nullptr;
        QLabel *percent = nullptr;
        NgSpeedBand *band = nullptr;
        QToolButton *pause = nullptr;
    };

    void rebuild(const QList<NgCopyJobs::Job> &jobs)
    {
        while (QLayoutItem *item = m_layout->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        m_rows.clear();
        const QColor accent = ngAccent();
        for (const auto &job : jobs) {
            Row row;
            auto *head = new QWidget(this);
            auto *headLayout = new QHBoxLayout(head);
            headLayout->setContentsMargins(0, 0, 0, 0);
            headLayout->setSpacing(10);
            auto *icon = new QLabel(head);
            const QString name = ngFileName(job.file);
            const QMimeType type = QMimeDatabase().mimeTypeForFile(name, QMimeDatabase::MatchExtension);
            icon->setPixmap(QIcon::fromTheme(type.iconName(), QIcon::fromTheme(QStringLiteral("folder"))).pixmap(32, 32));
            headLayout->addWidget(icon, 0, Qt::AlignVCenter);
            auto *texts = new QVBoxLayout;
            texts->setSpacing(0);
            row.title = new QLabel(head);
            QFont bold = font();
            bold.setWeight(QFont::DemiBold);
            row.title->setFont(bold);
            row.detail = new QLabel(head);
            QFont small = font();
            small.setPointSizeF(small.pointSizeF() * 0.9);
            row.detail->setFont(small);
            QPalette dim = row.detail->palette();
            QColor text = dim.color(QPalette::WindowText);
            text.setAlphaF(0.7);
            dim.setColor(QPalette::WindowText, text);
            row.detail->setPalette(dim);
            texts->addWidget(row.title);
            texts->addWidget(row.detail);
            headLayout->addLayout(texts, 1);
            row.percent = new QLabel(head);
            QFont big = font();
            big.setWeight(QFont::Bold);
            big.setPointSizeF(big.pointSizeF() * 1.15);
            row.percent->setFont(big);
            QPalette accentText = row.percent->palette();
            accentText.setColor(QPalette::WindowText, accent);
            row.percent->setPalette(accentText);
            headLayout->addWidget(row.percent, 0, Qt::AlignVCenter);
            m_layout->addWidget(head);

            row.band = new NgSpeedBand(this);
            m_layout->addWidget(row.band);

            auto *buttons = new QWidget(this);
            auto *buttonsLayout = new QHBoxLayout(buttons);
            buttonsLayout->setContentsMargins(0, 0, 0, 0);
            buttonsLayout->setSpacing(6);
            auto *hint = new QLabel(ngTr("Click the pill: the notification", "Clic sulla pillola: la notifica"), buttons);
            hint->setFont(small);
            hint->setPalette(dim);
            buttonsLayout->addWidget(hint, 1);
            const QString id = job.id;
            if (job.suspendable) {
                row.pause = new QToolButton(buttons);
                row.pause->setAutoRaise(true);
                row.pause->setIconSize(QSize(16, 16));
                const bool paused = job.paused;
                connect(row.pause, &QToolButton::clicked, this, [id, paused] {
                    paused ? NgCopyJobs::self()->resume(id) : NgCopyJobs::self()->suspend(id);
                });
                buttonsLayout->addWidget(row.pause);
            }
            if (job.killable) {
                auto *cancel = new QToolButton(buttons);
                cancel->setAutoRaise(true);
                cancel->setIconSize(QSize(16, 16));
                cancel->setIcon(QIcon::fromTheme(QStringLiteral("dialog-cancel")));
                cancel->setToolTip(ngTr("Cancel", "Annulla"));
                connect(cancel, &QToolButton::clicked, this, [id] {
                    NgCopyJobs::self()->cancel(id);
                });
                buttonsLayout->addWidget(cancel);
            }
            m_layout->addWidget(buttons);
            m_rows.append(row);
        }
    }

    QVBoxLayout *m_layout;
    QList<Row> m_rows;
    QString m_shape;
};

// ---------------------------------------------------------------------------------------------------------------------

NgCopyPill::NgCopyPill(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_Hover);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_hoverTimer.setSingleShot(true);
    m_hoverTimer.setInterval(300);
    connect(&m_hoverTimer, &QTimer::timeout, this, [this] {
        if (m_card && !underMouse() && !m_card->underMouse()) {
            m_card->hide();
        }
    });
    NgCopyJobs::self()->addViewer();
    connect(NgCopyJobs::self(), &NgCopyJobs::changed, this, &NgCopyPill::refresh);
    refresh();
}

NgCopyPill::~NgCopyPill()
{
    NgCopyJobs::self()->removeViewer();
}

QString NgCopyPill::label() const
{
    const auto jobs = NgCopyJobs::self()->jobs();
    if (jobs.isEmpty()) {
        return {};
    }
    const QString name = ngShortName(jobs.constLast().summary);
    return jobs.size() > 1 ? name + QStringLiteral(" +%1").arg(jobs.size() - 1) : name;
}

QSize NgCopyPill::sizeHint() const
{
    const auto jobs = NgCopyJobs::self()->jobs();
    if (jobs.isEmpty()) {
        return QSize(0, 26);
    }
    const auto &job = jobs.constLast();
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    QFont boldest = font();
    boldest.setWeight(QFont::Bold);
    const int text = QFontMetrics(bold).horizontalAdvance(label()) + 6 + QFontMetrics(boldest).horizontalAdvance(ngTr("%1%", "%1%").arg(job.percent));
    const QString left = job.paused ? ngTr("paused", "in pausa") : ngTimeLeft(job);
    const int rest = left.isEmpty() ? 0 : 6 + fontMetrics().horizontalAdvance(left);
    return QSize(6 + 16 + 7 + text + rest + 11, 26);
}

void NgCopyPill::refresh()
{
    setVisible(!NgCopyJobs::self()->jobs().isEmpty());
    updateGeometry();
    update();
    if (m_card && NgCopyJobs::self()->jobs().isEmpty()) {
        m_card->hide();
    }
}

void NgCopyPill::paintEvent(QPaintEvent *)
{
    const auto jobs = NgCopyJobs::self()->jobs();
    if (jobs.isEmpty()) {
        return;
    }
    const auto &job = jobs.constLast();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor accent = ngAccent();
    const QColor ink = palette().color(QPalette::WindowText);
    const QRectF pill = QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5);
    QColor fill = accent;
    fill.setAlphaF(underMouse() || (m_card && m_card->isVisible()) ? 0.28 : 0.16);
    QColor edge = accent;
    edge.setAlphaF(0.5);
    painter.setPen(QPen(edge, 1));
    painter.setBrush(fill);
    painter.drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);
    ngDrawRing(painter, QRectF(7, height() / 2.0 - 7, 14, 14), job.percent, ink, accent);
    qreal x = 6 + 16 + 7;
    QFont bold = font();
    bold.setWeight(QFont::DemiBold);
    painter.setFont(bold);
    painter.setPen(ink);
    const QString name = label();
    painter.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, name);
    x += QFontMetrics(bold).horizontalAdvance(name) + 6;
    QFont boldest = font();
    boldest.setWeight(QFont::Bold);
    painter.setFont(boldest);
    painter.setPen(accent);
    const QString percent = ngTr("%1%", "%1%").arg(job.percent);
    painter.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, percent);
    x += QFontMetrics(boldest).horizontalAdvance(percent) + 6;
    const QString left = job.paused ? ngTr("paused", "in pausa") : ngTimeLeft(job);
    if (!left.isEmpty()) {
        QColor dim = ink;
        dim.setAlphaF(0.7);
        painter.setFont(font());
        painter.setPen(dim);
        painter.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, left);
    }
}

void NgCopyPill::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    m_hoverTimer.stop();
    if (!m_card) {
        m_card = new NgCopyCard(this);
        m_card->hovered = [this](bool in) {
            in ? m_hoverTimer.stop() : m_hoverTimer.start();
        };
    }
    m_card->refresh();
    m_card->adjustSize();
    // under the pill, its right edge under the pill's (the pill stands near the window's right end)
    const QPoint at = mapToGlobal(QPoint(width() - m_card->width(), height() + 4));
    m_card->move(at);
    m_card->show();
    update();
}

void NgCopyPill::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hoverTimer.start();
    update();
}

void NgCopyPill::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !rect().contains(event->position().toPoint())) {
        return;
    }
    // the notification back, large: of every job the pill stands for
    if (m_card) {
        m_card->hide();
    }
    const auto jobs = NgCopyJobs::self()->jobs();
    for (const auto &job : jobs) {
        NgCopyJobs::self()->restore(job.id);
    }
}

#include "moc_ngcopypill.cpp"
