/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef NGRECENTOVERVIEW_H
#define NGRECENTOVERVIEW_H

#include <QAbstractScrollArea>
#include <QDate>
#include <QHash>
#include <QList>
#include <QMap>
#include <QPointer>
#include <QUrl>

class NgRecentView;
class NgRecentWatch;

/**
 * dolphin-ng: what the Information panel shows over the list of what happened lately while nothing is selected
 * there, in place of "a folder, modified today". A calendar with how much each day holds, to go to a day of the
 * list; the projects one was working on, with their last files; the files one came back to most often.
 *
 * The figures come from the file change service (ng-fsevents) where it runs, which knows every file of two weeks;
 * else from the list itself, which is shorter, and then nothing is said about how often a file was worked on.
 */
class NgRecentOverview : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit NgRecentOverview(QWidget *parent = nullptr);

    /** asks again what happened (at most every few seconds) */
    void refresh();

Q_SIGNALS:
    void folderRequested(const QUrl &url);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    struct Seen {
        QString path;
        qint64 when = 0; // milliseconds
        bool created = false;
    };
    struct ProjectFile {
        QString path;
        QString shown; // from the project's root
        qint64 when = 0;
    };
    struct Project {
        QString root;
        qint64 last = 0;
        int count = 0;
        int today = 0;
        QList<struct ProjectFile> files; // its latest
    };
    struct Again {
        QString path;
        uint times = 0;
    };
    struct Hit {
        QRect rect;
        int action = 0; // 1 the month before, 2 the month after, 3 a day (the list goes to it), 5 open a project's folder,
                        // 6 only that project in the list (or all of it again), 7 the folder of a file one came back to,
                        // 8 open a file of a project (index: project * 100 + file)
        int index = 0;
    };

    void askService();
    void askList();
    void digest();
    QString rootOf(const QString &path);
    NgRecentView *listView() const;
    void act(const Hit &hit);

    QMap<QDate, uint> m_days;
    QMap<QDate, uint> m_serviceDays; // what the file change service said of them
    QPointer<NgRecentView> m_daysFrom; // the list whose days the calendar counts
    void takeDaysFromList();
    QList<Seen> m_seen; // the latest first
    QMap<QDate, uint> m_listDays; // what the list itself has, by day
    QList<Seen> m_listSeen;
    QList<Project> m_projects;
    QList<Again> m_again;
    QHash<QString, QString> m_roots; // a folder -> the project it belongs to
    QDate m_month; // its first day
    QDate m_selected;
    bool m_fromService = false;
    bool m_countsFromService = false;
    qint64 m_asked = 0;
    bool m_askAgain = false; // asked while the last answers were too fresh, or on their way: asked in a moment
    int m_pending = 0;
    QList<Hit> m_hits;
    int m_hover = -1;
    int m_height = 0;
    int m_head = 0;
    NgRecentWatch *m_watch = nullptr; // beside the item view, which does not say when its list changed
    QPointer<NgRecentView> m_watched; // the list whose narrowing to a folder this panel follows // the height of the title, which does not scroll
};

#endif
