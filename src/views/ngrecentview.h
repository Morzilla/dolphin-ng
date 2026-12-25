/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "dolphin_export.h"

#include <QAbstractScrollArea>
#include <QDate>
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QPixmap>
#include <QSet>
#include <QUrl>

class NgRecentWatch;

class QPropertyAnimation;

/**
 * dolphin-ng: the list of what happened lately (ng-recent, ngrecent:/) as a story of the days: one card per file
 * with what happened to it, which application did it, its size and the time; things done in one go (an archive
 * unpacked, a synchronisation) are one card that opens in place on its files, with what can be done about it
 * underneath. It stands in for the item view while that list is on show (NG setting RECENT_LOOK, "classic" for
 * the item view).
 */
class DOLPHIN_EXPORT NgRecentView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit NgRecentView(QWidget *parent = nullptr);

    void setUrl(const QUrl &url);
    /** reads the list again (the window's Reload), the files of its operations too */
    void refresh();
    /** the list came to the front: looked at again, and what is on show changes only if the list did */
    void lookAgain();
    /**
     * What to see. @p events: a sum of 1 what is new (made, downloaded, added), 2 what was modified, 4 what was only
     * opened; 0: everything that was made or changed. @p kinds: a sum of 1 << NgKind::Category (pictures, documents…);
     * 0: every kind. Within each the choices add up (new or modified); the two together narrow (… that are pictures).
     * @p who: 1 what the user did, 2 what was done by things that work on their own (a synchronisation, an updater),
     * 3 both.
     */
    void setFilters(int events, int kinds, int who = 1);
    int eventFilter() const;
    int kindFilter() const;
    /** how many files and folders of each NgKind::Category the list holds, the ones inside the operations too
     *  (before the filter by kind) */
    QList<int> kindCounts() const;
    /** how many files and folders the list shows on each day, with the filters it has now: an operation counts for
     *  its files (the calendar beside the list says these, 2026-12-04) */
    QMap<QDate, uint> dayCounts() const;
    QUrl url() const;
    /** scrolls to what happened on @p day (to the nearest earlier day when the list has nothing of that one) */
    void showDay(const QDate &day);
    /** only what is in @p folder (a path) shows, under a line that says so and takes the limit away; empty: everything */
    void setFolder(const QString &folder);
    QString folder() const;

Q_SIGNALS:
    /** the list was narrowed to a folder, or shows everything again (see setFolder) */
    void folderChanged();
    /** the list was read again: other kinds of file may be in it */
    void contentChanged();
    /** a button of the mouse was pressed over the list */
    void pressed();
    /** a list that was on show holds other things now */
    void listUpdated();
    /** what the list shows changed (read again, or filtered otherwise): see dayCounts() */
    void shownChanged();

    /** a folder is to be shown (the folder of an operation, the one a file is in) */
    void folderRequested(const QUrl &url);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    struct Entry {
        QString name;
        QString path; // the real file or, for an operation, the folder its files are in
        QUrl url; // what to list for an operation, what to open for a file
        QString what; // "Modified with GIMP"
        QString by; // "GIMP"
        QString mime;
        qint64 size = -1;
        qint64 when = 0; // seconds
        int hue = -1;
        bool folder = false;
        bool group = false;
        int count = 0;
        int made = 0;
        bool automatic = false;
        QString id; // for an operation: its number
        QList<Entry> children;
        bool loaded = false;
        int listed = 0; // an operation: how many of its files ng-recent listed (before the filter by kind)
    };
    struct Row {
        enum Type { Day, File, Group, Foot, Banner } type = File;
        QDate date; // Day: which one
        QRect rect;
        int entry = -1; // index into m_entries
        int child = -1; // index into its children, or -1
        QString text; // Day: its title
    };
    struct Button {
        QRect rect;
        int entry = -1;
        int action = 0; // 1 show all, 2 open the folder, 3 hide this operation, 4 always leave this folder out
    };

    void reload(bool everything = false);
    void showFresh();
    QString keyOf(const Row &row) const;
    static bool same(const QList<Entry> &a, const QList<Entry> &b);
    void forgetOldPictures(const QList<Entry> &before, const QList<Entry> &now);
    void loadChildren(const QString &id, const QUrl &url);
    void layoutRows();
    void applyKinds();
    void requestPreviews(const QList<Entry> &entries);
    int rowAt(const QPoint &pos) const;
    const Entry *entryOf(const Row &row) const;
    void open(const Entry &entry);
    void act(const Button &button);
    void paintEntry(QPainter &painter, const Row &row, const Entry &entry, bool hovered);
    void paintFoot(QPainter &painter, const Row &row, const Entry &entry);

    QUrl m_url;
    QList<Entry> m_entries;
    QList<Row> m_rows;
    QList<Button> m_buttons;
    QSet<QString> m_toggled; // the operations clicked: closed when they start open, open when they start closed
    bool isOpen(const QString &id) const;
    QSet<QString> m_showAll;
    QHash<QString, QPixmap> m_previews; // path -> picture
    QSet<QString> m_previewAsked;
    int m_hover = -1;
    int m_hoverButton = -1;
    QString m_selected; // the path of the selected file (not its row: the rows are made anew when anything opens)
    int m_contentHeight = 0;
    bool m_loading = false;
    int m_events = 0;
    int m_kinds = 0;
    int m_who = 1;
    bool m_whoChosen = false; // whether m_who was chosen here (else the address says whose changes are listed)
    QPropertyAnimation *m_glide = nullptr; // the scrolling of showDay()
    QString m_folder; // only what is in this folder shows (see setFolder)
    int m_generation = 0; // goes up with every reload: answers about the members of an older list are dropped
    // the files of the operations of a fresh list being read: the list is shown once they are all in (or after a
    // moment), not again at each answer
    int m_childrenPending = 0;
    bool m_settling = false;
    static int whoOf(const QUrl &url);
    void leaveOut(const QString &line); // a line more in the file change service's exclusions of this user
    QUrl listUrl() const; // the list asked of ng-recent for m_who
    QHash<QString, QList<Entry>> m_members; // operation -> the files ng-recent lists for it
    QSet<QString> m_membersAsked;
    QList<Entry> m_listed; // what the list holds, before the filter by kind
    NgRecentWatch *m_watch; // says when to look at the list again
    bool m_shown = false; // what is on show is the list asked for (not still the one before, or nothing yet)
    bool m_changed = false; // what was read differs from what is on show
    bool m_waiting = false; // it is shown when the pointer is free
    bool m_again = false; // asked to read the list while it was being read: read once more
    bool m_everything = false; // … with the files of the operations
    QDate m_laidOut; // the day the titles ("Today") were written
    QElapsedTimer m_press; // since the last click, which may be the first of two
};
