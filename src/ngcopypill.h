/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef NGCOPYPILL_H
#define NGCOPYPILL_H

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWidgetAction>

/**
 * dolphin-ng: the copies, moves and other work on files that were minimised out of their notification, as Plasma's
 * notifications tell them on the session bus (Notifications NG: org.kde.plasmashell, /org/kde/ng/Jobs,
 * org.kde.ng.Jobs). One list for the whole process; every window of every Dolphin NG shows the same, whoever started
 * the work (another Dolphin NG, the desktop, another program).
 *
 * While a pill shows them the process holds org.kde.ng.JobsShown on the bus: the panel then leaves these jobs to us.
 */
class NgCopyJobs : public QObject
{
    Q_OBJECT
public:
    struct Job {
        QString id;
        QString summary;
        QString file; // the file going now, as an address
        QString dest; // where the job goes
        int percent = 0;
        bool paused = false;
        bool suspendable = false;
        bool killable = false;
        qint64 files = 0;
        qint64 totalFiles = 0;
        qint64 bytes = 0;
        qint64 totalBytes = 0;
        qint64 speed = 0;
    };

    static NgCopyJobs *self();
    QList<Job> jobs() const
    {
        return m_jobs;
    }
    // the speeds seen so far (one a second at most), the oldest first
    QList<qint64> speeds(const QString &id) const
    {
        return m_speeds.value(id);
    }

    void restore(const QString &id);
    void suspend(const QString &id);
    void resume(const QString &id);
    void cancel(const QString &id);

    // a pill is there / is gone: while any is, the process holds org.kde.ng.JobsShown
    void addViewer();
    void removeViewer();

Q_SIGNALS:
    void changed();

private Q_SLOTS:
    void onChanged(const QString &json);

private:
    explicit NgCopyJobs(QObject *parent = nullptr);
    void fetch();
    void call(const QString &method, const QString &id);
    QList<Job> m_jobs;
    QHash<QString, QList<qint64>> m_speeds;
    int m_viewers = 0;
};

class NgCopyCard;

/**
 * dolphin-ng: a minimised copy as a pill of the title row, as Plasma's panel shows it when no Dolphin NG is open: a
 * ring of how far it has come, its name, the percentage in the accent, the time left. Under the pointer a card with
 * what it is (where from, where to, its speed so far, pause and cancel); a click brings its notification back.
 */
class NgCopyPill : public QWidget
{
    Q_OBJECT
public:
    explicit NgCopyPill(QWidget *parent = nullptr);
    ~NgCopyPill() override;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void refresh();
    QString label() const;
    QPointer<NgCopyCard> m_card;
    QTimer m_hoverTimer;
};

/**
 * dolphin-ng: the pill as an action, for a bar that lays out actions (with the window manager's title bar there is
 * no title row: it stands before the jobs button)
 */
class NgCopyPillAction : public QWidgetAction
{
    Q_OBJECT
public:
    explicit NgCopyPillAction(QObject *parent)
        : QWidgetAction(parent)
    {
        setObjectName(QStringLiteral("ng_copy_pill"));
    }

protected:
    QWidget *createWidget(QWidget *parent) override
    {
        return new NgCopyPill(parent);
    }
};

#endif
