/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include "dolphin_export.h"

#include <QElapsedTimer>
#include <QObject>

#include <functional>

class QTimer;
class QWidget;

namespace KIO
{
class UDSEntry;
}

/**
 * dolphin-ng: when to look again at the list of what happened lately (ngrecent:/). Nobody tells when there is more in
 * it: it is looked at again when the view comes to the front (its window activated, its tab shown), and at a calm pace
 * while it is in sight. Making the list can take seconds of work where much happens, so the pace follows what the last
 * look took, and coming to the front many times in a row is one look and another one after it.
 */
class DOLPHIN_EXPORT NgRecentWatch : public QObject
{
    Q_OBJECT

public:
    /** @p look starts a look at the list, which says so with started() and ended(). @p wanted: whether @p widget
     *  shows that list now */
    NgRecentWatch(QWidget *widget, std::function<bool()> wanted, std::function<void()> look, int pace = 10000);
    ~NgRecentWatch() override;

    /** the view came to the front: looked at now, or in a moment when that was just done */
    void front();
    /** the list is being asked for, whoever wanted it */
    void started();
    void ended();
    bool looking() const
    {
        return m_running;
    }
    /** the same list is being asked for beside the looks (by the model of the items) */
    void beside(bool asking);

    /** something is held or open that a change underneath would disturb: a button of the mouse (a drag too), a menu */
    static bool busy();
    /** a figure of what a line of the list says: it changes with anything a view shows of it */
    static size_t figure(const KIO::UDSEntry &entry);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    bool inSight() const;
    void look();

    QWidget *m_widget;
    std::function<bool()> m_wanted;
    std::function<void()> m_look;
    int m_pace;
    QTimer *m_calm; // in sight: again after a while
    QTimer *m_soon; // once more, when the worker does not answer with what it kept any longer
    QElapsedTimer m_since; // since the last look began
    qint64 m_took = 0;
    void count(bool &one, bool on);
    static int s_running; // how many are asking for a list in this program: ng-recent answers one after the other
    bool m_running = false;
    bool m_beside = false;
    bool m_queued = false; // the look may have waited for another's, and got the list made for that one
    bool m_cameToFront = false; // the look is for that: followed by another when it was answered at once
    bool m_changedMeanwhile = false; // it came to the front during the look: followed by another
};
