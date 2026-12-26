/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "ngrecentwatch.h"

#include <KIO/UDSEntry>

#include <QApplication>
#include <QEvent>
#include <QTimer>
#include <QWidget>
#include <QWindow>

// (ng-recent answers for three seconds with the list it made last)
static const int s_kept = 3200;

NgRecentWatch::NgRecentWatch(QWidget *widget, std::function<bool()> wanted, std::function<void()> look, int pace)
    : QObject(widget)
    , m_widget(widget)
    , m_wanted(std::move(wanted))
    , m_look(std::move(look))
    , m_pace(pace)
    , m_calm(new QTimer(this))
    , m_soon(new QTimer(this))
{
    m_widget->installEventFilter(this);
    m_soon->setSingleShot(true);
    connect(m_soon, &QTimer::timeout, this, [this] {
        if (inSight()) {
            this->look();
        }
    });
    m_calm->setInterval(m_pace);
    connect(m_calm, &QTimer::timeout, this, [this] {
        // (a window beside the one in use is in sight too: looked at every third time)
        if (inSight() && (m_widget->window()->isActiveWindow() || !m_since.isValid() || m_since.elapsed() >= qint64(m_calm->interval()) * 5 / 2)) {
            this->look();
        }
    });
    m_calm->start();
}

NgRecentWatch::~NgRecentWatch()
{
    count(m_running, false);
    count(m_beside, false);
}

int NgRecentWatch::s_running = 0;

void NgRecentWatch::count(bool &one, bool on)
{
    if (one != on) {
        one = on;
        s_running += on ? 1 : -1;
    }
}

void NgRecentWatch::beside(bool asking)
{
    count(m_beside, asking);
}

bool NgRecentWatch::inSight() const
{
    // (a window that is minimised, or on another desktop, is not exposed)
    if (!m_widget->isVisible() || m_widget->window()->isMinimized() || !m_wanted()) {
        return false;
    }
    const QWindow *window = m_widget->window()->windowHandle();
    return !window || window->isExposed() || m_widget->window()->isActiveWindow();
}

void NgRecentWatch::look()
{
    if (!m_running) {
        m_look();
    }
}

void NgRecentWatch::front()
{
    if (!m_widget->isVisible() || !m_wanted()) {
        return;
    }
    if (m_running) {
        m_changedMeanwhile = true; // (what is being read may be from before)
        return;
    }
    const qint64 apart = qMax<qint64>(s_kept, m_took * 2);
    m_cameToFront = true;
    if (m_since.isValid() && m_since.elapsed() < apart) {
        if (!m_soon->isActive()) {
            m_soon->start(int(apart - m_since.elapsed()));
        }
        return;
    }
    look();
}

void NgRecentWatch::started()
{
    if (!m_running) {
        m_queued = s_running > 0;
    }
    count(m_running, true);
    m_since.start();
    if (m_soon->isActive()) {
        m_soon->stop();
        m_cameToFront = true;
    }
}

void NgRecentWatch::ended()
{
    if (!m_running) {
        return;
    }
    count(m_running, false);
    m_took = m_since.elapsed();
    m_calm->start(qBound(m_pace, int(m_took) * 10, 120000));
    // an answer that came at once may be the list as it was up to three seconds ago (another view asked for it): looked
    // at once more after that. One that took its time was made anew, unless it had to wait for another's
    const bool again = m_changedMeanwhile || (m_cameToFront && (m_took < 1000 || m_queued));
    m_cameToFront = false;
    m_changedMeanwhile = false;
    if (again) {
        // (of the time a queued one took, part was not its own)
        m_soon->start(m_queued ? s_kept : int(qMax<qint64>(s_kept, m_took * 2)));
    }
}

bool NgRecentWatch::busy()
{
    return QApplication::mouseButtons() != Qt::NoButton || QApplication::activePopupWidget();
}

size_t NgRecentWatch::figure(const KIO::UDSEntry &entry)
{
    return qHashMulti(0,
                      entry.stringValue(KIO::UDSEntry::UDS_NAME),
                      entry.stringValue(KIO::UDSEntry::UDS_COMMENT),
                      entry.numberValue(KIO::UDSEntry::UDS_ACCESS_TIME, 0),
                      // (a folder's own size, which moves with every file put in it, is shown nowhere)
                      entry.isDir() ? -1LL : entry.numberValue(KIO::UDSEntry::UDS_SIZE, -1),
                      entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 8),
                      entry.stringValue(KIO::UDSEntry::UDS_EXTRA + 10));
}

bool NgRecentWatch::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_widget && (event->type() == QEvent::WindowActivate || event->type() == QEvent::Show)) {
        // (after the event: the window knows that it is active, the view what it shows)
        QTimer::singleShot(0, this, &NgRecentWatch::front);
    }
    return QObject::eventFilter(watched, event);
}

#include "moc_ngrecentwatch.cpp"
