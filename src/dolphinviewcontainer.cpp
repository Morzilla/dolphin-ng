/*
 * SPDX-FileCopyrightText: 2007 Peter Penz <peter.penz19@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphinviewcontainer.h"
#include "views/ngrecentview.h"
#include "kitemviews/kitemlistcontainer.h"

#include "admin/bar.h"
#include "admin/workerintegration.h"
#include "dolphin_compactmodesettings.h"
#include "dolphin_contentdisplaysettings.h"
#include "dolphin_detailsmodesettings.h"
#include "dolphin_generalsettings.h"
#include "dolphin_iconsmodesettings.h"
#include "dolphindebug.h"
#include "dolphinplacesmodelsingleton.h"
#include "filterbar/filterbar.h"
#include "global.h"
#include "kitemviews/kfileitemmodel.h"
#include "kitemviews/kitemlistcontainer.h"
#include "kitemviews/kitemlistwidget.h"
#include "search/bar.h"
#include "selectionmode/topbar.h"
#include "statusbar/dolphinstatusbar.h"

#include <KActionCollection>
#include <KApplicationTrader>
#include <KFileItemActions>
#include <KFilePlacesModel>
#include <KIO/JobUiDelegateFactory>
#include <KIO/MkpathJob>
#include <KIO/ApplicationLauncherJob>
#include <QWidgetAction>
#include <QFileInfo>
#include <KMessageBox>
#include <KIO/OpenUrlJob>
#include <KIO/Paste>
#include <KIO/PreviewJob>
#include <KUrlMimeData>
#include <KLocalizedString>
#include <KProtocolManager>
#include <KShell>
#include <kio_version.h>

#ifndef QT_NO_ACCESSIBILITY
#include <QAccessible>
#endif
#include <QApplication>
#include <QDesktopServices>
#include <QDropEvent>
#include <QGraphicsView>
#include <QGridLayout>
#include <QHBoxLayout>
#include <memory>
#include <QLabel>
#include <QLineEdit>
#include <QActionGroup>
#include <functional>
#include <QPointer>
#include <QResizeEvent>
#include <QMouseEvent>
#include <QMenu>
#include <QToolButton>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>

#include <cmath>
#include <QImageReader>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QLocale>
#include <QStackedLayout>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMimeDatabase>
#include <QScreen>
#include <QCursor>
#include <QVideoSink>
#include <QVideoFrame>
#include <QAudioOutput>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QSlider>
#include <QMovie>
#include <QIconEngine>
#include <QPainter>
#include <QSignalBlocker>
#include <QPushButton>
#include <QVBoxLayout>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStyle>
#include <QScopeGuard>
#include <QCheckBox>
#include <QTimer>
#include <QVariantAnimation>
#include <QUrl>
#include <QUrlQuery>

bool isSearchUrl(const QUrl &url)
{
    return url.scheme().contains(QLatin1String("search"));
}

// An overview of the widgets contained by this ViewContainer
struct LayoutStructure {
    int searchBar = 0;
    int adminBar = 1;
    int messageWidget = 2;
    int selectionModeTopBar = 3;
    int sortBar = 4; // dolphin-ng
    int view = 5;
    int selectionModeBottomBar = 6;
    int filterBar = 7;
    int statusBar = 8;
};
constexpr LayoutStructure positionFor;

// dolphin-ng: a layout that puts its items one after the other and wraps to a new line when the width runs out
class NgFlowLayout : public QLayout
{
public:
    NgFlowLayout(QWidget *parent, int hSpacing, int vSpacing)
        : QLayout(parent)
        , m_hSpacing(hSpacing)
        , m_vSpacing(vSpacing)
    {
    }
    ~NgFlowLayout() override
    {
        while (QLayoutItem *item = takeAt(0)) {
            delete item;
        }
    }
    void addItem(QLayoutItem *item) override
    {
        m_items.append(item);
    }
    int count() const override
    {
        return m_items.size();
    }
    QLayoutItem *itemAt(int index) const override
    {
        return m_items.value(index);
    }
    QLayoutItem *takeAt(int index) override
    {
        return (index >= 0 && index < m_items.size()) ? m_items.takeAt(index) : nullptr;
    }
    Qt::Orientations expandingDirections() const override
    {
        return {};
    }
    bool hasHeightForWidth() const override
    {
        return true;
    }
    int heightForWidth(int width) const override
    {
        return doLayout(QRect(0, 0, width, 0), true);
    }
    // Called with the width the layout is about to place its widgets in, before it does: what the owner shortens
    // to fit (buttons that keep only their icon) is settled in the same pass that places them, as the optional
    // widgets below are. Settled after the resize, a button that had just got its name back pushed its neighbour
    // onto a second line for a moment (2026-12-11).
    std::function<void(int)> beforeLayout;
    // The width a widget will have at that width of the layout, or -1 for its own: what beforeLayout is about to
    // make of it. Asked how tall it would be at a width, the layout answers with these too (a review's finding: it
    // answered with the buttons as they were, and the bar was given a second row for a moment).
    std::function<int(QWidget *, int)> widthAt;
    void setGeometry(const QRect &rect) override
    {
        if (beforeLayout && !m_inBefore) {
            m_inBefore = true;
            const QMargins margins = contentsMargins();
            beforeLayout(rect.width() - margins.left() - margins.right());
            m_inBefore = false;
        }
        // (the words that are there only while they fit are shown or hidden first: that invalidates the layout,
        // which is laid out right below, with them as they are now)
        if (!m_optional.isEmpty()) {
            const QMargins margins = contentsMargins();
            const int fit = optionalFit(rect.width() - margins.left() - margins.right());
            for (int i = 0; i < m_optional.size(); ++i) {
                if (m_optional.at(i) && m_optional.at(i)->isHidden() != (i >= fit)) {
                    m_optional.at(i)->setVisible(i < fit);
                }
            }
            if (fit != m_fit) {
                m_fit = fit;
                if (m_onFit) {
                    m_onFit(fit);
                }
            }
        }
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }
    // Widgets of this layout that are there only while everything fits on one line, the last of them going first;
    // `keeper` is counted at `keeperWidth` at least (a button whose text may grow). How many are there is decided
    // by the layout itself, in the same pass that places them, and in heightForWidth(): decided by the owner after
    // a resize, the window was painted in between with those of the width before, wrapped onto a second line
    // (the bar of the recent list, 2026-12-11). onFit is told when the number changes.
    void setOptional(const QList<QWidget *> &widgets, QWidget *keeper, int keeperWidth, std::function<void(int)> onFit)
    {
        m_optional.clear();
        for (QWidget *widget : widgets) {
            m_optional.append(widget);
        }
        m_keeper = keeper;
        m_keeperWidth = keeperWidth;
        m_onFit = std::move(onFit);
        m_fit = -1;
        invalidate();
    }
    int optionalFit(int room) const
    {
        int used = -m_hSpacing;
        for (QLayoutItem *item : m_items) {
            QWidget *widget = item->widget();
            if (!widget || m_optional.contains(widget) || widget->isHidden()) {
                continue;
            }
            used += qMax(hintOf(item).width(), widget == m_keeper ? m_keeperWidth : 0) + m_hSpacing;
        }
        int fit = 0;
        for (const QPointer<QWidget> &widget : m_optional) {
            if (!widget) {
                break;
            }
            const int width = widget->sizeHint().expandedTo(widget->minimumSize()).boundedTo(widget->maximumSize()).width();
            if (used + m_hSpacing + width > room) {
                break;
            }
            used += m_hSpacing + width;
            ++fit;
        }
        return fit;
    }
    QSize sizeHint() const override
    {
        return minimumSize();
    }
    QSize minimumSize() const override
    {
        QSize size;
        for (const QLayoutItem *item : m_items) {
            size = size.expandedTo(item->minimumSize());
        }
        const QMargins margins = contentsMargins();
        return size + QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
    }

private:
    int doLayout(const QRect &rect, bool testOnly) const
    {
        const QMargins margins = contentsMargins();
        const QRect area = rect.adjusted(margins.left(), margins.top(), -margins.right(), -margins.bottom());
        // (asked how tall it would be at a width: with the optional widgets that width would have, shown now or not)
        const int fit = m_optional.isEmpty() ? -1 : optionalFit(area.width());
        const auto absent = [this, fit](QLayoutItem *item) {
            const int optional = fit < 0 || !item->widget() ? -1 : m_optional.indexOf(item->widget());
            return optional >= 0 ? optional >= fit : item->isEmpty();
        };
        int y = area.y();
        int i = 0;
        while (i < m_items.size()) {
            // take as many items as fit on this line (at least one)
            int x = area.x();
            int lineHeight = 0;
            int last = i;
            while (last < m_items.size()) {
                if (absent(m_items.at(last))) {
                    ++last; // a hidden widget: no room, no spacing
                    continue;
                }
                const QSize hint = hintIn(m_items.at(last), area.width());
                if (last > i && x + hint.width() > area.right() + 1) {
                    break;
                }
                x += hint.width() + m_hSpacing;
                lineHeight = qMax(lineHeight, hint.height());
                ++last;
            }
            if (!testOnly) {
                x = area.x();
                for (int k = i; k < last; ++k) {
                    if (absent(m_items.at(k))) {
                        continue;
                    }
                    const QSize hint = hintIn(m_items.at(k), area.width());
                    m_items.at(k)->setGeometry(QRect(x, y + (lineHeight - hint.height()) / 2, hint.width(), hint.height()));
                    x += hint.width() + m_hSpacing;
                }
            }
            y += lineHeight + m_vSpacing;
            i = last;
        }
        return y - m_vSpacing - rect.y() + margins.bottom();
    }

    QSize hintIn(QLayoutItem *item, int room) const
    {
        QSize hint = hintOf(item);
        if (widthAt && item->widget()) {
            const int width = widthAt(item->widget(), room);
            if (width >= 0) {
                hint.setWidth(width);
            }
        }
        return hint;
    }
    // a widget's own fixed size counts (the item's cached hint missed a height fixed later: the sort pill)
    static QSize hintOf(QLayoutItem *item)
    {
        if (QWidget *widget = item->widget()) {
            return widget->sizeHint().expandedTo(widget->minimumSize()).boundedTo(widget->maximumSize());
        }
        return item->sizeHint();
    }

    QList<QLayoutItem *> m_items;
    int m_hSpacing;
    int m_vSpacing;
    QList<QPointer<QWidget>> m_optional;
    QPointer<QWidget> m_keeper;
    int m_keeperWidth = 0;
    int m_fit = -1;
    bool m_inBefore = false;
    std::function<void(int)> m_onFit;
};

// dolphin-ng: the bar above the two-line list, which has no column header. On one line (wrapping when narrow):
// "Sort by" — one button per visible role, clicking the active one reverses the order;
// "Filtri" — a button with a menu of filters: all, files only, and one per kind of file, each with its count.
// dolphin-ng: the quick view. While the pointer rests on the picture of a card, a larger rendition floats next to
// the card: the picture itself for images, the first page for PDFs. It never takes the mouse, so moving away
// (or scrolling, or clicking) simply ends it.
class NgQuickView : public QWidget
{
public:
    // A window of its own, of the kind tool tips are: it may leave Dolphin's window, up to the screen's edges (kept
    // inside the view it looked cramped, cut at the window's border and pushed to the other side of the pointer,
    // 2026-12-15). It takes neither the pointer nor the focus. On Wayland such a window is placed by the compositor
    // at every move, relative to Dolphin's: tried on KWin 6.8.4, it moves and leaves its parent.
    // CARDS_QUICKVIEW_WINDOW=inside keeps it a part of the view, as it was.
    explicit NgQuickView(DolphinView *view, QWidget *host)
        : QWidget(host,
                  ngSetting("CARDS_QUICKVIEW_WINDOW").toLower() == QLatin1String("inside")
                      ? Qt::Widget
                      : Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus)
        , m_host(host)
        , m_view(view)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        if (isWindow()) {
            setAttribute(Qt::WA_TranslucentBackground);
            setAttribute(Qt::WA_ShowWithoutActivating);
        }
        hide();
        // The view says when the pointer leaves the picture, but only while the pointer moves over the view: leaving
        // towards a panel or the bar, a list that changes under a still pointer, a switch to another window say
        // nothing, and the quick view stayed open. So while it is up it checks for itself that the pointer is still
        // on the item it was opened for.
        m_follow.setInterval(16);
        connect(&m_follow, &QTimer::timeout, this, [this] {
            if (isVisible()) {
                place();
            }
        });
        connect(&m_fade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            m_shown = value.toReal();
            update();
        });
        connect(&m_fade, &QVariantAnimation::finished, this, [this] {
            if (m_fade.endValue().toReal() <= 0.0) {
                m_follow.stop();
                m_side = 0;
                hide(); // (it has faded away)
            }
        });
        m_watch.setInterval(50); // (at 140 ms it stayed up visibly after the pointer had left for a panel or the bar)
        connect(&m_watch, &QTimer::timeout, this, [this] {
            const QPoint pointer = m_host->mapFromGlobal(QCursor::pos());
            if (m_url.isEmpty() || !m_host->isVisible() || !m_host->window()->isActiveWindow() || !m_anchor.adjusted(-2, -2, 2, 2).contains(pointer)) {
                end();
            }
        });
    }

    void showFor(const KFileItem &item, const QRect &itemRectGlobal)
    {
        if (item.isNull() || !item.isLocalFile()) {
            return;
        }
        m_watch.start();
        m_url = item.url();
        m_anchor = QRect(m_host->mapFromGlobal(itemRectGlobal.topLeft()), itemRectGlobal.size());
        const QSize limit(qMin(560, m_host->width() - 40), qMin(480, m_host->height() - 40));
        const qreal dpr = devicePixelRatioF();
        stopMotion();
        const QString mime = mimeOf(item);
        if (mime == QLatin1String("image/gif") || mime == QLatin1String("image/apng") || mime == QLatin1String("image/webp")) {
            // animated pictures play
            m_movie = new QMovie(item.localPath(), QByteArray(), this);
            if (m_movie->isValid()) {
                connect(m_movie, &QMovie::frameChanged, this, [this, limit] {
                    frame(m_movie->currentPixmap(), limit);
                });
                m_movie->start();
                return;
            }
            stopMotion();
        }
        if (mime.startsWith(QLatin1String("video/"))) {
            // videos play, muted, in a loop
            m_player = new QMediaPlayer(this);
            m_sink = new QVideoSink(this);
            m_player->setVideoSink(m_sink);
            m_player->setLoops(QMediaPlayer::Infinite);
            connect(m_sink, &QVideoSink::videoFrameChanged, this, [this, limit](const QVideoFrame &videoFrame) {
                const QImage image = videoFrame.toImage();
                if (!image.isNull()) {
                    frame(QPixmap::fromImage(image), limit);
                }
            });
            m_player->setSource(item.url());
            m_player->play();
            return;
        }
        if (mime.startsWith(QLatin1String("image/"))) {
            QImageReader reader(item.localPath());
            reader.setAutoTransform(true);
            QSize size = reader.size();
            if (size.isValid() && (size.width() > limit.width() * dpr || size.height() > limit.height() * dpr)) {
                size.scale(limit * dpr, Qt::KeepAspectRatio);
                reader.setScaledSize(size); // decoded at the size shown: quick even for large photos
            }
            setPicture(QPixmap::fromImage(reader.read()), limit);
        } else {
            // a PDF (or anything else with a thumbnailer): the preview job renders the first page
            KIO::PreviewJob *job = KIO::filePreview(KFileItemList{item}, limit * dpr);
            job->setScaleType(KIO::PreviewJob::Scaled);
            const QUrl url = m_url;
            connect(job, &KIO::PreviewJob::gotPreview, this, [this, url, limit](const KFileItem &, const QPixmap &pixmap) {
                if (url == m_url) {
                    setPicture(pixmap, limit);
                }
            });
        }
    }

    void end()
    {
        m_watch.stop();
        m_url.clear();
        stopMotion();
        // (It goes at once. It faded out for a while, 80 ms and then 45: a view on its way out stood in the way of
        // the next one, which came up where the old one was, and the going looked like a stutter, 2026-12-15. It
        // fades in only.)
        m_fade.stop();
        m_follow.stop();
        m_shown = 0.0;
        m_side = 0;
        hide();
    }

protected:
    void stopMotion()
    {
        if (m_movie) {
            m_movie->stop();
            m_movie->deleteLater();
            m_movie = nullptr;
        }
        if (m_player) {
            m_player->stop();
            m_player->deleteLater();
            m_player = nullptr;
        }
        if (m_sink) {
            m_sink->deleteLater();
            m_sink = nullptr;
        }
        m_playing = false;
    }

    // a frame of a movie or a video: the first one places the view, the others only replace the picture
    void frame(const QPixmap &pixmap, const QSize &limit)
    {
        if (pixmap.isNull() || m_url.isEmpty()) {
            return;
        }
        if (!m_playing) {
            m_playing = true;
            QPixmap first = pixmap;
            first.setDevicePixelRatio(1.0);
            setPicture(first, limit);
        } else {
            m_pixmap = pixmap;
            update();
        }
    }

    void setPicture(QPixmap pixmap, const QSize &limit)
    {
        if (pixmap.isNull() || m_url.isEmpty()) {
            return;
        }
        const qreal dpr = devicePixelRatioF();
        QSize shown = pixmap.size() / pixmap.devicePixelRatio();
        if (pixmap.devicePixelRatio() == 1.0) {
            shown = (QSizeF(pixmap.size()) / dpr).toSize();
            pixmap.setDevicePixelRatio(dpr);
        }
        if (shown.width() > limit.width() || shown.height() > limit.height()) {
            shown.scale(limit, Qt::KeepAspectRatio);
        }
        m_pixmap = pixmap;
        const int pad = 8;
        const QSize size = shown + QSize(2 * pad, 2 * pad);
        m_size = size;
        place();
        // (it comes up in a tenth of a second, not at a stroke; one that is up already, for the item before, stays up)
        if (!isVisible() || m_fade.endValue().toReal() < 1.0) {
            m_fade.stop();
            m_fade.setStartValue(isVisible() ? m_shown : 0.0);
            m_fade.setEndValue(1.0);
            m_fade.setDuration(110);
            m_fade.start();
        }
        show();
        raise();
        place(); // (once more now that it is shown: a window just made takes its place from this)
        update();
        m_follow.start();
    }

    // Where it stands: beside the pointer on the chosen side (CARDS_QUICKVIEW_SIDE left or right), or beside the card
    // ("auto"). Called again as the pointer moves, so that it follows it.
    void place()
    {
        const QSize size = m_size;
        if (size.isEmpty()) {
            return;
        }
        // where it may go, in the host's coordinates: the whole screen when it is a window of its own, the host otherwise
        QRect area(0, 0, m_host->width(), m_host->height());
        if (isWindow() && QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
            // (On Wayland a program is not told where its window is on the screen: the screen's rectangle "in the
            // host's coordinates" was reckoned as if Dolphin's window stood in the screen's top left corner, and
            // the view could never pass the window's left or top edge, the side it opens on by default, 2026-12-15.
            // No limit of ours there: the compositor, which does know, keeps such a window on the screen.)
            area = QRect(-100000, -100000, 200000, 200000);
        } else if (isWindow()) {
            const QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
            const QRect available = (screen ? screen : m_host->screen())->availableGeometry();
            area = QRect(m_host->mapFromGlobal(available.topLeft()), available.size());
        }
        const int left = area.left() + 6, right = area.right() - 5, top = area.top() + 6, bottom = area.bottom() - 5;
        // beside the card: to its right, else to its left; never over it, so that the pointer stays on the card
        int x = m_anchor.right() + 10;
        if (x + size.width() > right) {
            x = m_anchor.left() - 10 - size.width();
        }
        if (x < left) {
            x = qBound(left, m_anchor.center().x() - size.width() / 2, qMax(left, right - size.width()));
        }
        int y = m_anchor.center().y() - size.height() / 2;
        if (x < m_anchor.right() && x + size.width() > m_anchor.left()) {
            y = m_anchor.bottom() + 10; // no room at either side: below the card, or above it
            if (y + size.height() > bottom) {
                y = m_anchor.top() - 10 - size.height();
            }
        }
        // CARDS_QUICKVIEW_SIDE: left (default) or right of the pointer, or "auto": beside the card, as computed above
        const QString side = ngSetting("CARDS_QUICKVIEW_SIDE", QStringLiteral("left")).toLower();
        // (cards as rows, since 2026-12-15, asked for: it follows the pointer. Until then a card's view stood beside
        // the card, not to cover the actions and the eye on its picture: beside the pointer, never under it, it
        // leaves what the pointer is on in sight.)
        if (side != QLatin1String("auto")) {
            const QPoint pointer = m_host->mapFromGlobal(QCursor::pos());
            // on the chosen side of the pointer; when it does not fit there, on the other one, so that it never
            // covers what the pointer is on (the small previews of the rows sit at the very left of the view)
            const int leftX = pointer.x() - 18 - size.width(), rightX = pointer.x() + 18;
            const bool fitsLeft = leftX >= left, fitsRight = rightX + size.width() <= right;
            const bool wantRight = side == QLatin1String("right");
            // (The side is chosen when the view comes up, the wanted one if it fits there, and kept for as long as it
            // is up: chosen again at every move it jumped from one side of the pointer to the other as the pointer
            // crossed the last pixel where it still fitted, 2026-12-15. At the screen's edge it stops and the pointer
            // goes on over it, which costs nothing: it does not take the pointer.)
            if (m_side == 0) {
                m_side = (wantRight ? (fitsRight || !fitsLeft) : !(fitsLeft || !fitsRight)) ? 1 : -1;
            }
            x = m_side > 0 ? rightX : leftX;
            x = qBound(left, x, qMax(left, right - size.width()));
            y = pointer.y() - size.height() / 2;
        }
        y = qBound(top, y, qMax(top, bottom - size.height()));
        const QRect wanted(isWindow() ? m_host->mapToGlobal(QPoint(x, y)) : QPoint(x, y), size);
        if (geometry() != wanted) {
            setGeometry(wanted);
        }
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setOpacity(m_shown);
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(QColor(255, 255, 255, 46), 1));
        painter.setBrush(QColor(22, 23, 26, 242));
        painter.drawRoundedRect(frame, 12, 12);
        const QRectF inner = QRectF(rect()).adjusted(8, 8, -8, -8);
        QPainterPath clip;
        clip.addRoundedRect(inner, 7, 7);
        painter.setClipPath(clip);
        painter.drawPixmap(inner, m_pixmap, QRectF(m_pixmap.rect()));
    }

private:
    QString mimeOf(const KFileItem &item) const
    {
        const QString mime = m_view ? m_view->ngDisplayMime(item) : QString();
        return !mime.isEmpty() ? mime : (item.isMimeTypeKnown() ? item.mimetype() : QString());
    }

    QWidget *m_host;
    DolphinView *m_view;
    QUrl m_url;
    QTimer m_watch;
    QRect m_anchor;
    QSize m_size; // of the whole view, frame included
    QTimer m_follow; // while it is up: where the pointer is now
    QVariantAnimation m_fade;
    qreal m_shown = 0.0; // 0 not there, 1 whole
    int m_side = 0; // of the pointer: -1 left, 1 right, 0 not chosen yet (see place())
    QPixmap m_pixmap;
    QMovie *m_movie = nullptr;
    QMediaPlayer *m_player = nullptr;
    QVideoSink *m_sink = nullptr;
    bool m_playing = false;
};

static void ngOpenLightbox(DolphinView *view, const KFileItem &item); // see NgLightbox

// Breeze NG Aurora: the button of an open menu, painted the way the style paints a button joined to its menu. What
// is under it (the window's own glass) is cleared and the menu's sheet laid straight on the blur, as the menu itself
// lies: a sheet of colour over the window's glass came out a tone apart from the menu (more so the thinner the glass)
// A button that is on stands on a solid fill (the accent): its icon takes the colour of the text there, white or
// black, instead of the theme's own colour (dark glyphs on a dark blue, the accent's own blue on the accent). The
// icon is wrapped once; the colour is asked again at every paint (the accent may change)
class NgOnIconEngine : public QIconEngine
{
public:
    NgOnIconEngine(const QIcon &base, std::function<QColor()> colour)
        : m_base(base)
        , m_colour(std::move(colour))
    {
    }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
        painter->drawPixmap(rect, scaledPixmap(rect.size(), mode, state, dpr));
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override
    {
        QPixmap pixmap = m_base.pixmap(size, scale, mode, QIcon::Off);
        const QColor colour = m_colour ? m_colour() : QColor();
        if (state != QIcon::On || !colour.isValid() || mode == QIcon::Disabled || pixmap.isNull()) {
            return state == QIcon::On ? m_base.pixmap(size, scale, mode, state) : pixmap;
        }
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(QRect(QPoint(0, 0), pixmap.size()), colour);
        return pixmap;
    }
    QSize actualSize(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return m_base.actualSize(size, mode, state);
    }
    QIconEngine *clone() const override
    {
        return new NgOnIconEngine(m_base, m_colour);
    }
    QString key() const override
    {
        return QStringLiteral("NgOnIconEngine");
    }

private:
    QIcon m_base;
    std::function<QColor()> m_colour;
};

// keeps the icon of a checkable button wrapped in NgOnIconEngine, whatever icon it is given later (the sort segment's
// arrow changes with the order): looked at before every paint
class NgOnIcon : public QObject
{
public:
    NgOnIcon(QToolButton *button, std::function<QColor()> colour)
        : QObject(button)
        , m_colour(std::move(colour))
    {
        button->installEventFilter(this);
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Paint) {
            auto *button = static_cast<QToolButton *>(watched);
            const QIcon icon = button->icon();
            if (!icon.isNull() && icon.cacheKey() != m_wrapped) {
                const QIcon wrapped(new NgOnIconEngine(icon, m_colour));
                m_wrapped = wrapped.cacheKey();
                const QSignalBlocker blocker(button);
                button->setIcon(wrapped);
            }
        }
        return false;
    }

private:
    std::function<QColor()> m_colour;
    qint64 m_wrapped = 0;
};

// dolphin-ng: runs a function when the mouse is pressed on a widget (before the widget handles the press)
class NgPressWatch : public QObject
{
public:
    NgPressWatch(QObject *parent, std::function<void()> function)
        : QObject(parent)
        , m_function(std::move(function))
    {
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::MouseButtonPress) {
            m_function();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> m_function;
};

// dolphin-ng: the cross inside a pill button (the filter's): drawn in the text colour the button has now (white on
// the accent while the filter is on), a soft disc under the pointer
class NgPillCross : public QAbstractButton
{
public:
    explicit NgPillCross(QWidget *pill)
        : QAbstractButton(pill)
        , m_pill(pill)
    {
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::ArrowCursor);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        // (the style sheet colours an on pill's text, not its palette: the same colour as its icon, see watchOnIcons)
        const auto *pill = qobject_cast<const QAbstractButton *>(m_pill.data());
        const QPalette app = QApplication::palette();
        QColor ink = pill && pill->isChecked() ? (ngAurora() ? ngAuroraSelectionText(app) : ngSelectionText(app)) : app.color(QPalette::WindowText);
        if (underMouse() || isDown()) {
            QColor disc = ink;
            disc.setAlphaF(isDown() ? 0.30 : 0.20);
            painter.setPen(Qt::NoPen);
            painter.setBrush(disc);
            painter.drawEllipse(QRectF(rect()).adjusted(1, 1, -1, -1));
        }
        const QPointF c = QRectF(rect()).center();
        const qreal r = 3.6;
        painter.setPen(QPen(ink, 1.5, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(c + QPointF(-r, -r), c + QPointF(r, r));
        painter.drawLine(c + QPointF(r, -r), c + QPointF(-r, r));
    }

private:
    QPointer<QWidget> m_pill;
};

// dolphin-ng: calls a function whenever the watched widget is resized (a child kept at its edge)
class NgResizeFollow : public QObject
{
public:
    NgResizeFollow(QWidget *target, std::function<void()> function)
        : QObject(target)
        , m_function(std::move(function))
    {
        target->installEventFilter(this);
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Resize) {
            m_function();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> m_function;
};

// dolphin-ng: a bar button joining its menu (or leaving it) eases its bottom corners from round to square (or back)
// over 160 ms, so that the button flows into the menu rather than snapping. The bar's style sheet squares them at once
// for an open menu (menuOpen); while the animation runs the button carries a rule of its own with the corners' radius
// of the moment, which wins over the bar's, and drops it at the end
static void ngAnimateJoin(QToolButton *button, bool open)
{
    const qreal radius = button->property("ngPill").toBool() ? 13 : 6; // (as the sheet's rules)
    auto *animation = button->findChild<QVariantAnimation *>(QStringLiteral("_ng_join_animation"), Qt::FindDirectChildrenOnly);
    qreal from = open ? radius : 0;
    if (!animation) {
        animation = new QVariantAnimation(button);
        animation->setObjectName(QStringLiteral("_ng_join_animation"));
        QObject::connect(animation, &QVariantAnimation::valueChanged, button, [button, radius](const QVariant &value) {
            const QString own = button->property("_ng_own_sheet").toString();
            QString rule = QStringLiteral("border-bottom-left-radius: %1px; border-bottom-right-radius: %1px;").arg(value.toReal(), 0, 'f', 1);
            if (ngAurora() && button->property("menuOpen").toBool()) {
                // (opening: the edge comes with the sheet, at the pace of the menu's fade; whole at once it was a
                // dark outline round a button that was not there yet)
                const bool dark = ngIsDark(QApplication::palette());
                const qreal t = radius > 0 ? qBound(0.0, 1.0 - value.toReal() / radius, 1.0) : 1.0;
                rule += QStringLiteral(" border-color: rgba(%1, %2); border-bottom-color: transparent;")
                            .arg(dark ? QStringLiteral("255, 255, 255") : QStringLiteral("30, 42, 66"), QString::number((dark ? 0.08 : 0.34) * t, 'f', 3));
            }
            button->setStyleSheet(own + QStringLiteral("QToolButton { %1 }").arg(rule));
        });
        QObject::connect(animation, &QVariantAnimation::finished, button, [button] {
            button->setStyleSheet(button->property("_ng_own_sheet").toString()); // (the bar's rules again)
        });
        button->setProperty("_ng_own_sheet", button->styleSheet());
    } else if (animation->state() == QAbstractAnimation::Running) {
        from = animation->currentValue().toReal(); // (turned round halfway)
        animation->stop();
    }
    // (opening: as KWin fades the menu in, linear over 150 ms at the normal speed, so that the button and its menu
    // come as one movement; closing: the corners round off again in 160 ms)
    const qreal speed = KSharedConfig::openConfig(QStringLiteral("kdeglobals"))->group(QStringLiteral("KDE")).readEntry("AnimationDurationFactor", 1.0);
    animation->setDuration(open ? qBound(1, qRound(150 * speed), 600) : 160);
    animation->setEasingCurve(open ? QEasingCurve::Linear : QEasingCurve::OutCubic);
    animation->setStartValue(from);
    animation->setEndValue(open ? qreal(0) : radius);
    animation->start();
}

class NgOpenSheet : public QObject
{
public:
    NgOpenSheet(QToolButton *button, const QColor *sheet)
        : QObject(button)
        , m_sheet(sheet)
    {
        button->installEventFilter(this);
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Paint && m_sheet->isValid()) {
            auto *button = static_cast<QWidget *>(watched);
            if (button->property("menuOpen").toBool()) {
                const QRectF rect(button->rect());
                const qreal radius = button->property("ngPill").toBool() ? 13 : 6; // (as the sheet's rules)
                // square at the bottom, where the menu goes on; while the join eases in, the corners' radius of the moment
                qreal bottomRadius = 0;
                qreal shown = 1.0; // how much of the menu's sheet the button has, while the menu fades in
                if (auto *animation = button->findChild<QVariantAnimation *>(QStringLiteral("_ng_join_animation"), Qt::FindDirectChildrenOnly);
                    animation && animation->state() == QAbstractAnimation::Running) {
                    bottomRadius = animation->currentValue().toReal();
                    shown = radius > 0 ? qBound(0.0, 1.0 - bottomRadius / radius, 1.0) : 1.0;
                }
                const QRectF upper(rect.left(), rect.top(), rect.width(), rect.height() / 2);
                const QRectF lower(rect.left(), rect.center().y(), rect.width(), rect.height() / 2);
                QPainterPath top, bottom, upperClip, lowerClip;
                top.addRoundedRect(rect, radius, radius);
                upperClip.addRect(upper);
                bottom.addRoundedRect(rect, bottomRadius, bottomRadius);
                lowerClip.addRect(lower);
                QPainterPath path = top.intersected(upperClip).united(bottom.intersected(lowerClip));
                QPainter painter(button);
                painter.setRenderHint(QPainter::Antialiasing, true);
                if (shown < 1.0) {
                    // the menu is fading in: the button as it was at rest (its pill's veil), going, and the menu's
                    // sheet over it, coming, at the menu's own pace. (The sheet came whole at once, with the menu
                    // still nearly invisible under it: a click on the button, then the menu, two movements)
                    if (button->property("ngPill").toBool() && ngAurora()) {
                        painter.setOpacity(1.0 - shown);
                        painter.fillPath(path, ngAuroraVeil(ngIsDark(QApplication::palette()), true));
                    }
                    painter.setOpacity(shown);
                } else {
                    painter.setCompositionMode(QPainter::CompositionMode_Clear);
                    painter.fillPath(path, Qt::black);
                    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
                }
                // The sheet and its grain are Breeze NG's to paint: the style paints the menu, and this button is one
                // shape with it. (Until 2026-12-03 both were worked out here a second time, the colour, the tinge of
                // the accent, the grain, and every change to the menus in the style left the button a tone or a grain
                // apart from its menu until this copy was changed too; with packages of different days, always.)
                // What follows it is only for another style, or a Breeze NG from before that day.
                painter.save();
                painter.setClipPath(path, Qt::IntersectClip);
                const bool byStyle = QMetaObject::invokeMethod(QApplication::style(), "ngPaintJoinedSheet", Qt::DirectConnection, Q_ARG(QPainter *, &painter),
                                                               Q_ARG(QRectF, QRectF(button->rect())), Q_ARG(QWidget *, button));
                painter.restore();
                if (!byStyle) {
                    // the colour of the menu itself, as Breeze NG tells the button it joins: the one worked out here for
                    // it went its own way every time the style changed how see-through a menu is. That one only where the
                    // style says nothing (the first paint, another style)
                    const QColor told = button->property("_breeze_ng_joined_bg").value<QColor>();
                    // (a solid colour told for a see-through sheet is not the menu's: the menu is glass here)
                    painter.fillPath(path, told.isValid() && (told.alpha() < 255 || m_sheet->alpha() == 255) ? told : *m_sheet);
                    // the grain of the menu (Breeze NG lays the windows' grain on its menus): the same noise, as dense as the
                    // setting says. Without it the button was a smooth patch on a grained shape
                    const int grain = qBound(0, KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Common")).readEntry("AuroraGrain", 30), 100);
                    if (grain > 0) {
                        static QPixmap tile;
                        static int tileGrain = -1;
                        if (tile.isNull() || tileGrain != grain) {
                            // (as ngGrainTile in Breeze NG's helper: the same numbers give the same grain; and as strong
                            // as Breeze NG makes a menu's, ngMenuGrain there: the setting and 20)
                            tileGrain = grain;
                            const int reach = 2 + (grain + 20) / 10;
                            QImage image(128, 128, QImage::Format_ARGB32_Premultiplied);
                            quint32 seed = 0x9e3779b9u;
                            for (int y = 0; y < image.height(); ++y) {
                                QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
                                for (int x = 0; x < image.width(); ++x) {
                                    seed ^= seed << 13;
                                    seed ^= seed >> 17;
                                    seed ^= seed << 5;
                                    const int value = int(seed % quint32(2 * reach + 1)) - reach;
                                    line[x] = value >= 0 ? qPremultiply(qRgba(255, 255, 255, value)) : qPremultiply(qRgba(0, 0, 0, -value));
                                }
                            }
                            tile = QPixmap::fromImage(image);
                        }
                        painter.setClipPath(path);
                        painter.drawTiledPixmap(button->rect(), tile);
                    }
                }
            }
        }
        return false;
    }

private:
    const QColor *m_sheet;
};

// dolphin-ng: a choice that can be on with others (the filters of the recent list), as a word: nothing round it; off
// it is dimmed, on it is in the accent, a little bolder, on a faint fill and with a tick before it. (The colours
// come from the application's palette: this bar's own may be another one, and gave black on a dark window)
class NgWordChip : public QAbstractButton
{
public:
    NgWordChip(const QString &text, QWidget *parent)
        : QAbstractButton(parent)
    {
        setText(text);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setAttribute(Qt::WA_Hover);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override
    {
        // (as wide as it is written: on, it is bolder and has its tick. The bar is laid out again when one is
        // clicked, so the others make room)
        QFont shown = font();
        shown.setWeight(isChecked() ? QFont::DemiBold : QFont::Normal);
        return QSize(7 + (isChecked() ? 13 : 0) + QFontMetrics(shown).horizontalAdvance(label()) + 7, qMax(28, QFontMetrics(shown).height() + 10));
    }

    // (the desktop writes a keyboard accelerator into a button's text, "&Modified": not drawn here)
    QString label() const
    {
        QString shown = text();
        shown.replace(QLatin1String("&&"), QStringLiteral("\x01")).remove(QLatin1Char('&')).replace(QLatin1Char('\x01'), QLatin1Char('&'));
        return shown;
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QPalette pal = QApplication::palette();
        const bool dark = ngIsDark(pal);
        const QColor ink = pal.color(QPalette::WindowText);
        const QColor accent = ngAccent(pal.color(QPalette::Highlight), dark);
        const bool hovered = underMouse();
        const QRectF body = QRectF(rect()).adjusted(0.5, 2.5, -0.5, -2.5);
        if (isChecked() || hovered) {
            QColor fill = isChecked() ? accent : ink;
            fill.setAlphaF(isChecked() ? (hovered ? 0.22 : 0.15) : 0.07);
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            painter.drawRoundedRect(body, 8, 8);
        }
        QFont f = font();
        f.setWeight(isChecked() ? QFont::DemiBold : QFont::Normal);
        painter.setFont(f);
        QColor textInk = isChecked() ? accent : ink;
        textInk.setAlphaF(isChecked() ? 1.0 : (hovered ? 0.92 : 0.66));
        qreal x = 7;
        if (isChecked()) {
            painter.setPen(QPen(accent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const qreal mid = height() / 2.0;
            painter.drawPolyline(QPolygonF{QPointF(x, mid + 0.5), QPointF(x + 3.2, mid + 3.8), QPointF(x + 9, mid - 3.5)});
            x += 13;
        } else {
            x = 7;
        }
        painter.setPen(textInk);
        painter.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, label());
        if (hasFocus()) {
            QColor ring = accent;
            ring.setAlphaF(0.8);
            painter.setPen(QPen(ring, 1.4));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(body, 8, 8);
        }
    }
};

// A hairline between two groups of such words
class NgWordSeparator : public QWidget
{
public:
    explicit NgWordSeparator(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(7, 28);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        QColor line = QApplication::palette().color(QPalette::WindowText);
        line.setAlphaF(0.16);
        painter.fillRect(QRectF(3, 7, 1, height() - 14), line);
    }
};

// A menu that stays open while its boxes are ticked: several kinds are chosen in one go
class NgStayMenu : public QMenu
{
public:
    using QMenu::QMenu;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QAction *action = activeAction();
        if (action && action->isCheckable() && action->isEnabled()) {
            action->trigger();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }
};

class NgSortBar : public QWidget
{
public:
    explicit NgSortBar(QWidget *parent)
        : QWidget(parent)
        , m_view(nullptr)
    {
        setObjectName(QStringLiteral("ngSortBar"));
        applyChipStyle();
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(14, 4, 14, 11); // a little air between the bar and the files
        row->setSpacing(10);
        // the navigation buttons of the window, moved here from the toolbar (see setLeadingActions)
        m_leading = new QWidget(this);
        auto *leading = new QHBoxLayout(m_leading);
        leading->setContentsMargins(0, 0, 4, 0);
        m_leadingLayout = leading;
        leading->setSpacing(2);
        m_leading->hide();
        row->addWidget(m_leading, 0, Qt::AlignTop);
        m_flow = new NgFlowLayout(nullptr, 4, 4);
        m_flow->beforeLayout = [this](int room) {
            if (!m_recentBar && m_sortCompact) {
                fitNames(room);
            }
        };
        m_flow->widthAt = [this](QWidget *widget, int room) {
            auto *button = qobject_cast<QToolButton *>(widget);
            if (m_recentBar || !m_sortCompact || !button || !namedButtons().contains(button)) {
                return -1;
            }
            return itemWidth(button, !bareAt(room).contains(button));
        };
        m_flow->setContentsMargins(0, 0, 0, 0);
        row->addLayout(m_flow, 1);
        // this folder has a view of its own (its look of cards, its sorting or groups): an icon on the right says so,
        // and a click forgets it, back to the default view
        m_ownView = new QToolButton(this);
        m_ownView->setAutoRaise(true);
        m_ownView->setCheckable(true);
        m_ownView->setChecked(true); // in the accent: it stands out from the other buttons
        m_ownView->setToolButtonStyle(Qt::ToolButtonIconOnly);
        m_ownView->setProperty("ngPill", true); // (as tall as the buttons beside it, on the same row)
        m_ownView->setIconSize(QSize(20, 20)); // (the icon size of the buttons beside it: smaller, it stood shorter and higher)
        m_ownView->setIcon(QIcon::fromTheme(QStringLiteral("folder-favorites"), QIcon::fromTheme(QStringLiteral("bookmarks"))));
        m_ownView->setToolTip(ngTr("This folder has a view of its own (look of the cards, sorting, groups). Click to go back to the default view; "
                                   "hold for more.",
                                   "Questa cartella ha una vista sua (aspetto delle card, ordinamento, gruppi). Clic per tornare alla vista predefinita; "
                                   "tieni premuto per altro."));
        m_ownView->hide();
        {
            // held down (or with the right button): make this view the default of every folder, or forget it
            auto *menu = new QMenu(m_ownView);
            menu->addAction(QIcon::fromTheme(QStringLiteral("folder-favorites")), ngTr("Use this view for all folders", "Usa questa vista per tutte le cartelle"), this, [this] {
                if (m_view) {
                    m_view->ngMakeFolderViewDefault();
                }
                QTimer::singleShot(0, this, [this] {
                    rebuild();
                });
            });
            menu->addAction(QIcon::fromTheme(QStringLiteral("edit-undo")), ngTr("Back to the default view", "Torna alla vista predefinita"), m_ownView, &QToolButton::click);
            m_ownView->setMenu(menu);
            m_ownView->setPopupMode(QToolButton::DelayedPopup);
            m_ownView->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }")); // (the star alone, no arrow)
            m_ownView->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(m_ownView, &QWidget::customContextMenuRequested, menu, [this, menu] {
                menu->popup(m_ownView->mapToGlobal(QPoint(0, m_ownView->height())));
            });
        }
        connect(m_ownView, &QToolButton::clicked, this, [this] {
            m_ownView->setChecked(true);
            if (m_view) {
                m_view->ngResetFolderView();
            }
            QTimer::singleShot(0, this, [this] {
                rebuild();
            });
        });
        // files cut or copied are waiting in the clipboard: a button pastes them here (shown only then, and only where
        // they can go). Its name is KIO's own ("Paste 3 Items"), in every language
        m_paste = new QToolButton(this);
        m_paste->setObjectName(QStringLiteral("ngPasteButton"));
        m_paste->setAutoRaise(true);
        m_paste->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        m_paste->setProperty("ngPill", true);
        m_paste->setIconSize(QSize(20, 20));
        m_paste->setIcon(QIcon::fromTheme(QStringLiteral("edit-paste")));
        m_paste->hide();
        connect(m_paste, &QToolButton::clicked, this, [this] {
            if (m_view) {
                m_view->paste();
            }
        });
        connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
            updatePaste();
        });
        row->addWidget(m_paste, 0, Qt::AlignTop);
        row->addWidget(m_ownView, 0, Qt::AlignTop);

        // instant filter of the current folder: what you type narrows the list as you type
        m_row = row;
        makeFilter();
        // the buttons that stood after the location bar in the tool bar (split, search, the menu), when the window
        // moves them here and takes the field above next to the location bar (see setTrailingActions)
        m_trailing = new QWidget(this);
        m_trailing->setObjectName(QStringLiteral("ngTrailing"));
        auto *trailing = new QHBoxLayout(m_trailing);
        trailing->setContentsMargins(4, 0, 0, 0);
        trailing->setSpacing(6); // (the same gap between the pills and the flat icons: 2 px set the pills against each other)
        m_trailing->hide();
        row->addWidget(m_trailing, 0, Qt::AlignTop);
    }

    // the field that filters the folder. Made again when it is gone: the window moves it into the tool bar next to the
    // location bar, and saving a new tool bar configuration builds the tool bar anew, which deletes it (issue #10)
    void makeFilter()
    {
        m_filter = new QLineEdit(this);
        m_filter->setPlaceholderText(ngTr("Search in folder", "Cerca nella cartella"));
        m_filter->setClearButtonEnabled(true);
        m_filter->setFixedWidth(210);
        m_filter->setToolTip(ngTr("Show only the items whose name contains the text. Esc clears the field.", "Mostra solo gli elementi il cui nome contiene il testo. Esc svuota il campo."));
        if (m_row) {
            const int at = m_trailing ? m_row->indexOf(m_trailing) : -1;
            m_row->insertWidget(at, m_filter, 0, Qt::AlignTop);
        }
        connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &text) {
            if (m_view) {
                m_view->setNameFilter(text);
            }
        });
    }

    // The bar sits above the tabs and shows the active view: this moves it to another one.
    void follow(DolphinView *view)
    {
        if (m_view == view) {
            return;
        }
        if (m_view) {
            disconnect(m_view, nullptr, this, nullptr);
        }
        m_view = view;
        m_active = All;
        m_total = 0;
        if (m_filter && !m_filter->text().isEmpty()) {
            m_filter->clear();
        }
        if (!view) {
            rebuild();
            return;
        }
        connect(view, &DolphinView::urlChanged, this, [this] {
            if (m_filter && !m_filter->text().isEmpty()) {
                m_filter->clear(); // a new folder starts unfiltered
            }
            // (into the list of what happened lately, or out of it: the bar is another one there, see rebuild())
            const bool recent = recentStory();
            if (recent != m_recentBar) {
                rebuild();
            }
        });

        connect(view, &DolphinView::sortRoleChanged, this, [this] {
            rebuild();
        });
        connect(view, &DolphinView::sortOrderChanged, this, [this] {
            rebuild();
        });
        connect(view, &DolphinView::visibleRolesChanged, this, [this] {
            rebuild();
        });
        connect(view, &DolphinView::modeChanged, this, [this] {
            rebuild();
        });
        connect(view, &DolphinView::urlChanged, this, [this] {
            // a new folder starts unfiltered
            if (m_active != All) {
                m_active = All;
                m_view->ngSetKindFilter(0);
            }
            updatePaste();
        });
        connect(view, &DolphinView::directoryLoadingCompleted, this, [this] {
            count();
            updatePaste(); // (whether the clipboard can go here is known once the folder is)
        });
        connect(view, &DolphinView::itemCountChanged, this, [this] {
            count();
        });
        // grouping changed elsewhere (the View menu): the label of the groups button follows
        connect(view, &DolphinView::groupedSortingChanged, this, [this] {
            QTimer::singleShot(0, this, [this] {
                rebuild();
            });
        });
        connect(view, &DolphinView::viewSettingsChanged, this, [this] {
            QTimer::singleShot(0, this, [this] {
                updateOwnView();
            });
        });
        connect(view, &DolphinView::groupRoleChanged, this, [this] {
            QTimer::singleShot(0, this, [this] {
                rebuild();
            });
        });
        count();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        // not from inside the resize: the changes it makes resize this bar again (narrowing the window to the
        // panel's limit made them call each other until the stack ran out). Several resizes ask once
        if (!m_fitPending) {
            m_fitPending = true;
            QTimer::singleShot(0, this, [this] {
                m_fitPending = false;
                fitSorting();
            });
        }
    }

    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        // A global theme changes the colours, the widget style and the window decoration one after the other (the
        // decoration's name, read below, is written last). Rebuilding the sheet at the first sign left the colours of
        // the old theme in it: a button with its menu open stayed light under a dark theme. So: at every sign, and
        // once more when the change has settled. Setting the sheet is itself a style change: applyChipStyle() skips
        // a sheet that did not change, which ends the round.
        // (ApplicationPaletteChange too: with its style sheet the bar does not get PaletteChange for a new colour scheme)
        if (!m_sheetApplying && (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange || event->type() == QEvent::ApplicationPaletteChange)) {
            applyChipStyle();
            if (!m_sheetSettling) {
                m_sheetSettling = true;
                QTimer::singleShot(700, this, [this] {
                    m_sheetSettling = false;
                    applyChipStyle(true);
                    rebuild(); // (the pill of the sorting and the other pieces take their colours when they are made)
                });
            }
        }
    }

private:
    bool m_sheetSettling = false;
    bool m_sheetApplying = false;
    QColor m_openSheet; // Aurora: the sheet of an open menu's button, see NgOpenSheet (invalid: the style sheet paints it)
    // what the filter shows: everything, files only (no folders), or one NgKind::Category
    enum { All = -1, FilesOnly = NgKind::CategoryCount, ByHand = 1000, OnItsOwn = 1001 };

    // The chips and the search box draw themselves, the same under every widget style: a translucent
    // pill for the checked one, a fainter one on hover, no outlines that depend on the style's hover tracking.
    void applyChipStyle(bool force = false)
    {
        // (the application's palette: a widget with a style sheet does not take the new one when the scheme changes,
        // so its own palette kept the colours of the old scheme, and so did the text of the buttons)
        const QPalette palette = QApplication::palette();
        const QString ink = ngIsDark(palette) ? QStringLiteral("255, 255, 255") : QStringLiteral("0, 0, 0");
        // the sheet of a menu, as Breeze paints it: the window colour mixed with 30 % of the base colour
        const QColor window = palette.color(QPalette::Window), base = palette.color(QPalette::Base);
        const QColor menuSheet(qRound(window.red() * 0.7 + base.red() * 0.3), qRound(window.green() * 0.7 + base.green() * 0.3), qRound(window.blue() * 0.7 + base.blue() * 0.3));
        // the outline of a menu in Breeze NG: 10 % of ink (Soft), 16 % (Glass); the open button continues it
        const bool glass = KSharedConfig::openConfig(QStringLiteral("kwinrc"))->group(QStringLiteral("org.kde.kdecoration2")).readEntry("theme", QString()).contains(QLatin1String("Glass"));
        // (Aurora is glass too: Breeze NG draws its menus' edge at 16 % of ink. At 10 % the open button's edge was
        // fainter than the edge of the menu it is one shape with: the menu looked edged, the button not)
        // (dark Aurora: 8 %, as Breeze NG now draws the edge of a menu joined to its button, Helper::menuSheet)
        // (Aurora, light: 0.34. The menu's own edge of ink at 16 % lies on its shadow and reads about twice as dark:
        // measured on a screenshot, 161 for the menu's edge beside 196 for the button's at 16 %)
        const QString menuEdge = ngAurora() ? (ngIsDark(palette) ? QStringLiteral("0.08") : QStringLiteral("0.34")) : glass ? QStringLiteral("0.16") : QStringLiteral("0.10");
        // Breeze NG Aurora: glass without rims. (The window's own look, which needs Breeze NG as the widget style too: with
        // the Aurora decoration and stock Breeze the open button was left see-through, the desktop showing through it)
        const bool aurora = ngAurora();
        QString sheet = QStringLiteral("QToolButton { border: 1px solid transparent; border-radius: 6px; padding: 3px 7px; background: transparent; color: %4; }"
                                     "QToolButton:hover { background: rgba(%1, 0.08); }"
                                     "QToolButton:pressed { background: rgba(%1, 0.14); }"
                                     "QToolButton:checked { background: rgba(%1, 0.16); border-color: rgba(%1, 0.20); }"
                                     "QToolButton:checked:hover { background: rgba(%1, 0.20); }"
                                     "QToolButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: right center; left: -3px; }"
                                     // the same room around every arrow: 6 px after the text, 7 px before the edge (measured).
                                     // A menu button (sorting, filters, groups) reserves its arrow in the padding...
                                     "QToolButton[popupMode=\"2\"] { padding-right: 11px; }"
                                     "QToolButton[popupMode=\"2\"]::menu-indicator { subcontrol-origin: padding; subcontrol-position: right center; left: 0px; right: 4px; }"
                                     // ...and a button with its own arrow part (the cards one) in that part
                                     "QToolButton[popupMode=\"1\"] { padding-right: 12px; }"
                                     "QToolButton::menu-button { border: none; width: 18px; padding-right: 6px; }"
                                     "QToolButton[menuOpen=\"true\"], QToolButton[menuOpen=\"true\"]:hover, QToolButton[menuOpen=\"true\"]:checked, QToolButton[menuOpen=\"true\"]:pressed { background: %2; border-color: rgba(%1, %3); border-bottom-color: %2; border-bottom-left-radius: 0; border-bottom-right-radius: 0; }"
                                     "QLineEdit { border: 1px solid rgba(%1, 0.14); border-radius: 9px; padding: 3px 8px; background: rgba(%1, 0.06); color: %4; }"
                                     "QLineEdit { placeholder-text-color: rgba(%1, 0.5); }"
                                     "QLineEdit:hover { border-color: rgba(%1, 0.22); }"
                                     "QLineEdit:focus { border-color: rgba(%1, 0.34); background: rgba(%1, 0.08); }"
                                     // back and forward in one pill, round ends (its height is fixed: 32)
                                     "QWidget#navPill { background: rgba(%1, 0.05); border: 1px solid rgba(%1, 0.09); border-radius: 16px; }"
                                     "QWidget#navPill QToolButton { padding: 2px 11px; border-radius: 13px; }"
                                     // the buttons moved in from the tool bar (the menu, stash...) are icons: no arrow. The menu
                                     // button gets its menu only when clicked, and showed an arrow stuck to its icon while open
                                     // the bar's buttons with a name (groups, cards, filters, rows, columns, split) stand on the veil of
                                     // the sort pill, round like it: every control of the bar the same kind of thing
                                     "QToolButton[ngPill=\"true\"] { background: rgba(%1, 0.05); border-color: rgba(%1, 0.09); border-radius: 13px; padding-left: 10px; }"
                                     "QToolButton[ngPill=\"true\"][toolButtonStyle=\"0\"] { padding-left: 7px; padding-right: 7px; }" // (an icon alone: centred)
                                     "QToolButton[ngPill=\"true\"][ngClearable=\"true\"] { padding-right: 30px; }" // (the filter's cross inside it)
                                     "QToolButton[ngPill=\"true\"][ngClearable=\"true\"]::menu-indicator { position: relative; left: -22px; }" // (its arrow before the cross)
                                     "QToolButton[ngPill=\"true\"]:hover { background: rgba(%1, 0.10); }"
                                     "QToolButton[ngPill=\"true\"]:checked { background: rgba(%1, 0.16); border-color: rgba(%1, 0.20); }"
                                     "QWidget#ngTrailing QToolButton::menu-indicator { image: none; width: 0px; }"
                                     "QWidget#ngTrailing QToolButton[popupMode=\"2\"] { padding-right: 7px; }")
                          .arg(ink, menuSheet.name(), menuEdge, palette.color(QPalette::WindowText).name());
        if (!aurora) {
            // what is on wears the accent, with the accent's own text colour (as a selection): not a grey of ink
            const QColor accent = palette.color(QPalette::Highlight);
            const QColor accentHover = accent.lighter(110);
            m_onText = ngSelectionText(palette);
            const QString on = QStringLiteral("background: %1; border-color: %1; color: %2;").arg(accent.name(), m_onText.name());
            sheet.replace(QStringLiteral("QToolButton:checked { background: rgba(%1, 0.16); border-color: rgba(%1, 0.20); }").arg(ink), QStringLiteral("QToolButton:checked { %1 }").arg(on));
            sheet.replace(QStringLiteral("QToolButton:checked:hover { background: rgba(%1, 0.20); }").arg(ink), QStringLiteral("QToolButton:checked:hover { background: %1; border-color: %1; }").arg(accentHover.name()));
            sheet.replace(QStringLiteral("QToolButton[ngPill=\"true\"]:checked { background: rgba(%1, 0.16); border-color: rgba(%1, 0.20); }").arg(ink), QStringLiteral("QToolButton[ngPill=\"true\"]:checked { %1 }").arg(on));
        }
        if (aurora) {
            sheet.replace(QStringLiteral("QToolButton:checked { background: rgba(%1, 0.16); border-color: rgba(%1, 0.20); }").arg(ink), QStringLiteral("QToolButton:checked { background: rgba(%1, 0.16); }").arg(ink));
            sheet.replace(QStringLiteral("QLineEdit { border: 1px solid rgba(%1, 0.14);").arg(ink), QStringLiteral("QLineEdit { border: 1px solid transparent;"));
            sheet.replace(QStringLiteral("QLineEdit:hover { border-color: rgba(%1, 0.22); }").arg(ink), QStringLiteral("QLineEdit:hover { background: rgba(%1, 0.10); }").arg(ink));
            // one intensity for every surface at rest (Breeze NG's setting), the accent for what is on
            const bool dark = ngIsDark(palette);
            const QString veil = QString::number(ngAuroraVeil(dark, true).alphaF(), 'f', 3);
            const QString veilInk = dark ? QStringLiteral("255, 255, 255") : ngAuroraFrostRgb(); // (light schemes: frost, tinged by the accent)
            const QColor accent = ngAuroraSelection(palette);
            const QColor accentHover = ngAuroraSelection(palette, 0.08);
            const QString accentRgb = QStringLiteral("%1, %2, %3").arg(accent.red()).arg(accent.green()).arg(accent.blue());
            if (!dark) {
                // light schemes: the pointer brings frost, not a shade of ink
                sheet.replace(QStringLiteral("QToolButton:hover { background: rgba(%1, 0.08); }").arg(ink), QStringLiteral("QToolButton:hover { background: rgba(255, 255, 255, 0.50); }"));
                sheet.replace(QStringLiteral("QToolButton:pressed { background: rgba(%1, 0.14); }").arg(ink), QStringLiteral("QToolButton:pressed { background: rgba(255, 255, 255, 0.70); }"));
            }
            sheet.replace(QStringLiteral("padding: 3px 8px; background: rgba(%1, 0.06);").arg(ink), QStringLiteral("padding: 3px 8px; background: rgba(%1, %2);").arg(veilInk, veil));
            sheet.replace(QStringLiteral("QWidget#navPill { background: rgba(%1, 0.05); border: 1px solid rgba(%1, 0.09);").arg(ink), QStringLiteral("QWidget#navPill { background: rgba(%1, %2); border: 0;").arg(veilInk, veil));
            // the bar's buttons with a name: the veil of every other surface (frost, white, on a light scheme), no edge
            sheet.replace(QStringLiteral("QToolButton[ngPill=\"true\"] { background: rgba(%1, 0.05); border-color: rgba(%1, 0.09);").arg(ink),
                          QStringLiteral("QToolButton[ngPill=\"true\"] { background: rgba(%1, %2); border-color: transparent;").arg(veilInk, veil));
            sheet.replace(QStringLiteral("QToolButton[ngPill=\"true\"]:hover { background: rgba(%1, 0.10); }").arg(ink),
                          QStringLiteral("QToolButton[ngPill=\"true\"]:hover { background: rgba(%1, %2); }").arg(veilInk, QString::number(qMin(1.0, ngAuroraVeil(dark, true).alphaF() + (dark ? 0.06 : 0.20)), 'f', 3)));
            m_onText = ngAuroraSelectionText(palette);
            sheet.replace(QStringLiteral("QToolButton:checked { background: rgba(%1, 0.16); }").arg(ink), QStringLiteral("QToolButton:checked { background: rgba(%1, %2); color: %3; }").arg(accentRgb, QString::number(accent.alphaF(), 'f', 2), ngAuroraSelectionText(palette).name()));
            // (and a button with a name that is on: the accent too, not the grey of the pill's rule)
            sheet.replace(QStringLiteral("QToolButton[ngPill=\"true\"]:checked { background: rgba(%1, 0.16); border-color: rgba(%1, 0.20); }").arg(ink),
                          QStringLiteral("QToolButton[ngPill=\"true\"]:checked { background: rgba(%1, %2); border-color: transparent; color: %3; }").arg(accentRgb, QString::number(accent.alphaF(), 'f', 2), ngAuroraSelectionText(palette).name()));
            sheet.replace(QStringLiteral("QToolButton:checked:hover { background: rgba(%1, 0.20); }").arg(ink), QStringLiteral("QToolButton:checked:hover { background: rgba(%1, %2, %3, %4); }").arg(accentHover.red()).arg(accentHover.green()).arg(accentHover.blue()).arg(QString::number(accentHover.alphaF(), 'f', 2)));
            // the open button wears the menu's sheet: see-through in Aurora, at the menu's own opacity (Breeze NG's
            // setting; solid there means the opaque sheet of a joined menu in Aurora), over the window's glass
            const int menuOpacity = KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Style")).readEntry("MenuOpacity", 100);
            // (Aurora's menu: a tone lifted 10 % from the window's colour, opaque when joined: as Helper::menuSheet in Breeze NG)
            const QColor inkColor = dark ? QColor(255, 255, 255) : QColor(0, 0, 0);
            // (light schemes: frost, towards white and denser, as there)
            const qreal lift = dark ? 0.1 : 0.7;
            const QColor liftTo = dark ? inkColor : QColor(255, 255, 255);
            QColor lifted(qRound(window.red() * (1 - lift) + liftTo.red() * lift), qRound(window.green() * (1 - lift) + liftTo.green() * lift), qRound(window.blue() * (1 - lift) + liftTo.blue() * lift));
            {
                // (and a tinge of the accent, as Helper::menuSheet has since 2026-12-02: without it the open button
                // stayed white under a menu tinged by the accent. As much as Breeze NG's setting says, AuroraMenuAccent)
                const QColor tinge = ngAuroraAccent(palette, 1.0);
                const qreal t = qBound(0, KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Common")).readEntry("AuroraMenuAccent", 20), 60) / 100.0;
                lifted = QColor(qRound(lifted.red() * (1 - t) + tinge.red() * t), qRound(lifted.green() * (1 - t) + tinge.green() * t), qRound(lifted.blue() * (1 - t) + tinge.blue() * t));
            }
            const QString menuGlass = QStringLiteral("rgba(%1, %2, %3, %4)").arg(lifted.red()).arg(lifted.green()).arg(lifted.blue()).arg(QString::number((menuOpacity >= 100 ? 100 : qMax(menuOpacity, 30)) / 100.0, 'f', 2));
            Q_UNUSED(menuGlass)
            // (painted by NgOpenSheet, on the blur: the sheet's own rule only keeps the edge)
            // (as dense as Breeze NG makes a menu joined to its button, Helper::menuSheet: the menus' opacity, where
            // "solid", the setting's default, means Aurora's own glass, 38 % dark and 72 % light; joined, never under
            // 90 %. Solid was taken for solid here: with the default setting the button was an opaque block on a glass menu)
            // (and since the evening of 2026-12-01 a joined menu is solid there, whatever the setting: so is its button)
            const int joinedOpacity = 100;
            Q_UNUSED(menuOpacity)
            m_openSheet = QColor(lifted.red(), lifted.green(), lifted.blue(), qRound(255 * joinedOpacity / 100.0));
            sheet.replace(QStringLiteral("background: %1; border-color").arg(menuSheet.name()), QStringLiteral("background: transparent; border-color"));
            sheet.replace(QStringLiteral("border-bottom-color: %1;").arg(menuSheet.name()), QStringLiteral("border-bottom-color: transparent;"));
            if (!dark) {
                // (light schemes: Breeze NG's ink is a deep slate, not black, and so is the edge of its menus)
                sheet.replace(QStringLiteral("background: transparent; border-color: rgba(0, 0, 0, %1)").arg(menuEdge), QStringLiteral("background: transparent; border-color: rgba(30, 42, 66, %1)").arg(menuEdge));
            }
        } else {
            m_openSheet = QColor();
        }
        m_sheetApplying = true; // setting a sheet sends style changes of its own: changeEvent() ignores them
        if (force) {
            setStyleSheet(QString()); // have every child polished again from the palette of now
        }
        if (sheet != styleSheet()) {
            setStyleSheet(sheet);
        }
        m_sheetApplying = false;
        watchOnIcons();
    }

    // the icons of the bar's buttons that can be on take the colour of the text on the fill they get then
    void watchOnIcons()
    {
        const auto buttons = findChildren<QToolButton *>();
        for (QToolButton *button : buttons) {
            if (button->isCheckable() && !button->property("_ng_on_icon").toBool()) {
                button->setProperty("_ng_on_icon", true);
                new NgOnIcon(button, [this] {
                    // the colour the style sheet gave the text on the fill when it was built (asked again here, the look
                    // could have changed since: a dark blue icon by white text on the accent)
                    if (m_onText.isValid()) {
                        return m_onText;
                    }
                    const QPalette palette = QApplication::palette();
                    return ngAurora() ? ngAuroraSelectionText(palette) : ngSelectionText(palette);
                });
            }
        }
    }

    QToolButton *chip(const QString &text, bool checked)
    {
        auto *button = new QToolButton(this);
        button->setAutoRaise(true);
        button->setCheckable(true);
        button->setChecked(checked);
        button->setText(text);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        m_flow->addWidget(button);
        return button;
    }

    void caption(const QString &text)
    {
        auto *label = new QLabel(text, this);
        label->setEnabled(false); // dimmed, it is only a caption
        label->setContentsMargins(0, 0, 6, 0);
        m_flow->addWidget(label);
    }

public:
    // The filters as the sidebar section shows them: what can be chosen now, with how many items each
    struct FilterEntry {
        QString label;
        int count;
        int id;
        bool active;
        QString icon;
    };
    QList<FilterEntry> filters() const
    {
        QList<FilterEntry> entries;
        // The list of what happened lately in its own view: the kinds and their numbers are that view's (the files
        // inside the operations count; the operations themselves are not a kind), and the rows that are on are the
        // kinds chosen, here or in the bar
        if (recentStory()) {
            const auto *recentView = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly);
            if (!recentView) {
                return entries;
            }
            const QString names[NgKind::CategoryCount] = {ngTr("Folders", "Cartelle"),       ngTr("Images", "Immagini"),          ngTr("Documents", "Documenti"),
                                                          ngTr("Spreadsheets", "Fogli"),     ngTr("Archives", "Archivi"),         ngTr("Audio and video", "Audio e video"),
                                                          ngTr("Code and data", "Codice e dati"), ngTr("Packages", "Pacchetti"), ngTr("Other", "Altro")};
            static const char *const pictures[NgKind::CategoryCount] = {"folder", "image-x-generic", "x-office-document", "x-office-spreadsheet", "application-zip",
                                                                        "video-x-generic", "application-json", "application-x-rpm", "unknown"};
            const QList<int> counts = recentView->kindCounts();
            const int kinds = m_view->property("_ng_recent_kinds").toInt();
            int total = 0;
            for (int count : counts) {
                total += count;
            }
            if (total == 0) {
                return entries;
            }
            const int filesMask = ((1 << int(NgKind::CategoryCount)) - 1) & ~(1 << int(NgKind::Folder));
            entries.append({ngTr("All", "Tutti"), total, All, kinds == 0, QStringLiteral("view-grid")});
            if (counts.at(NgKind::Folder) > 0 && counts.at(NgKind::Folder) < total) {
                entries.append({ngTr("Files", "File"), total - counts.at(NgKind::Folder), FilesOnly, kinds == filesMask, QStringLiteral("text-plain")});
            }
            for (int i = 0; i < NgKind::CategoryCount; ++i) {
                if (counts.at(i) > 0 || (kinds & (1 << i))) {
                    entries.append({names[i], counts.at(i), i, kinds != filesMask && (kinds & (1 << i)), QString::fromLatin1(pictures[i])});
                }
            }
            return entries;
        }
        if (!m_view || m_total == 0 || m_total > 4000) {
            return entries;
        }
        const QString labels[NgKind::CategoryCount] = {ngTr("Folders", "Cartelle"), ngTr("Images", "Immagini"), ngTr("Documents", "Documenti"), ngTr("Spreadsheets", "Fogli"), ngTr("Archives", "Archivi"), ngTr("Audio and video", "Audio e video"), ngTr("Code and data", "Codice e dati"), ngTr("Packages", "Pacchetti"), ngTr("Other", "Altro")};
        static const char *const icons[NgKind::CategoryCount] = {"folder", "image-x-generic", "x-office-document", "x-office-spreadsheet", "application-zip", "video-x-generic", "application-json", "application-x-rpm", "unknown"};
        entries.append({ngTr("All", "Tutti"), m_total, All, m_active == All, QStringLiteral("view-grid")});
        const int folders = m_counts[NgKind::Folder];
        if (folders > 0 && folders < m_total) {
            entries.append({ngTr("Files", "File"), m_total - folders, FilesOnly, m_active == FilesOnly, QStringLiteral("text-plain")});
        }
        for (int i = 0; i < NgKind::CategoryCount; ++i) {
            if (m_counts[i] > 0) {
                entries.append({labels[i], m_counts[i], i, m_active == i, QString::fromLatin1(icons[i])});
            }
        }
        return entries;
    }
    void setFilter(int id)
    {
        if (id == ByHand || id == OnItsOwn) {
            // (not a filter of what is listed: the other of the two lists)
            QUrl url(id == OnItsOwn ? QStringLiteral("ngrecent:/automatic") : QStringLiteral("ngrecent:/"));
            url.setQuery(QStringLiteral("title=") + QString::fromLatin1(QUrl::toPercentEncoding(id == OnItsOwn ? ngTrc("files written by programs on their own", "Automatic", "Automatici") : ngTr("Recent Files", "File recenti"))));
            if (onOpenUrl && m_view && url.path() != (m_view->url().path().isEmpty() ? QStringLiteral("/") : m_view->url().path())) {
                onOpenUrl(url);
            }
            return;
        }
        if (recentStory()) {
            // (that view filters by kind itself: the item view underneath is left as it is)
            const int filesMask = ((1 << int(NgKind::CategoryCount)) - 1) & ~(1 << int(NgKind::Folder));
            const int kinds = id == All ? 0 : id == FilesOnly ? filesMask : (id >= 0 && id < NgKind::CategoryCount) ? (1 << id) : 0;
            m_view->setProperty("_ng_recent_kinds", kinds);
            if (auto *recentView = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly)) {
                recentView->setFilters(m_view->property("_ng_recent_events").toInt(), kinds, m_view->property("_ng_recent_who").toInt());
            }
            rebuild();
            return;
        }
        setActive(id);
    }
    std::function<void(const QUrl &)> onOpenUrl;
    std::function<void()> onFiltersChanged;

private:
    // whether the view shows the list of what happened lately in its own view (not the item view)
    bool recentStory() const
    {
        return m_view && m_view->url().scheme() == QLatin1String("ngrecent") && !m_view->url().path().startsWith(QLatin1String("/op/"))
            && ngSetting("RECENT_LOOK").toLower() != QLatin1String("classic");
    }
    bool m_recentBar = false;
    bool m_recentRetry = false;
    // The recent list's bar: the four kinds one looks for most are words while the bar has the room on one line, and
    // boxes in the menu of the other kinds where it has not, the last first. Both are always there, one of the two
    // shown: the layout decides how many words (NgFlowLayout::setOptional), the boxes and the button's title follow.
    QList<QPointer<QWidget>> m_recentKindChips;
    QList<QPointer<QAction>> m_recentKindActions;
    QPointer<QToolButton> m_recentMore;
    int m_recentFit = 4;
    QString recentMoreTitle() const
    {
        QStringList chosen;
        if (m_recentMore && m_recentMore->menu()) {
            const auto actions = m_recentMore->menu()->actions();
            for (const QAction *action : actions) {
                if (action->isVisible() && action->isChecked()) {
                    chosen.append(action->text());
                }
            }
        }
        return chosen.isEmpty() ? ngTr("Other kinds", "Altri tipi") : chosen.size() == 1 ? chosen.constFirst() : ngTr("Other kinds: %1", "Altri tipi: %1").arg(chosen.size());
    }
    void applyRecentFit()
    {
        if (!m_recentMore) {
            return;
        }
        for (int i = 0; i < m_recentKindActions.size(); ++i) {
            if (m_recentKindActions.at(i)) {
                m_recentKindActions.at(i)->setVisible(i >= m_recentFit);
            }
        }
        const QString title = recentMoreTitle();
        if (m_recentMore->text() != title) {
            m_recentMore->setText(title);
        }
    }
    QPointer<NgRecentView> m_recentWatched;

    // A button that opens a menu: while the menu is open the button loses its own highlight and takes the colour
    // of the menu, so that the two read as one piece (the style joins them, see Breeze NG).
    void menuButton(QToolButton *button)
    {
        QMenu *menu = button->menu();
        if (!menu) {
            return;
        }
        new NgOpenSheet(button, &m_openSheet);
        auto repolish = [button](bool open) {
            button->setProperty("menuOpen", open);
            button->style()->unpolish(button);
            button->style()->polish(button);
            ngAnimateJoin(button, open); // (the corners ease into the menu, or back)
            button->update();
        };
        connect(menu, &QMenu::aboutToShow, button, [repolish] {
            repolish(true);
        });
        connect(menu, &QMenu::aboutToHide, button, [repolish] {
            repolish(false);
        });
    }

    // a button whose menu is opened by someone else (no QToolButton::menu(), or not through it): the menu showing when
    // the button is pressed is taken as its own, and the button takes the menu's colour while it is open
    void joinOpenedMenu(QToolButton *button)
    {
        if (button->property("_ng_join_watch").toBool()) {
            return;
        }
        button->setProperty("_ng_join_watch", true);
        new NgOpenSheet(button, &m_openSheet);
        auto repolish = [button](bool open) {
            button->setProperty("menuOpen", open);
            button->style()->unpolish(button);
            button->style()->polish(button);
            ngAnimateJoin(button, open); // (the corners ease into the menu, or back)
            button->update();
        };
        auto watch = [button, repolish] {
            // (after the press has gone round: the menu is shown by then)
            QTimer::singleShot(0, button, [button, repolish] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu || button->property("menuOpen").toBool()) {
                    return;
                }
                repolish(true);
                QObject::connect(menu, &QMenu::aboutToHide, button, [repolish] {
                    repolish(false);
                }, Qt::SingleShotConnection);
            });
        };
        connect(button, &QToolButton::pressed, button, watch);
        connect(button, &QToolButton::triggered, button, watch);
        // (a real press on a button that pops its menu up at once sends no "pressed": the press itself is watched; the
        // menu runs its own event loop inside the press, where the check queued here comes round)
        button->installEventFilter(new NgPressWatch(button, watch));
        if (button->menu()) {
            connect(button->menu(), &QMenu::aboutToShow, button, [repolish] {
                repolish(true);
            });
            connect(button->menu(), &QMenu::aboutToHide, button, [repolish] {
                repolish(false);
            });
        }
    }

public:
    QLineEdit *filterField()
    {
        if (!m_filter) {
            makeFilter();
        }
        return m_filter;
    }

    void setTrailingActions(const QList<QAction *> &actions)
    {
        QLayout *layout = m_trailing->layout();
        while (QLayoutItem *item = layout->takeAt(0)) {
            if (QWidget *widget = item->widget()) {
                if (auto *owner = qobject_cast<QWidgetAction *>(widget->property("_ng_widget_action").value<QObject *>())) {
                    owner->releaseWidget(widget);
                } else {
                    widget->deleteLater();
                }
            }
            delete item;
        }
        for (QAction *action : actions) {
            if (action->isSeparator()) {
                continue;
            }
            if (auto *widgetAction = qobject_cast<QWidgetAction *>(action)) {
                // (the menu button: an action that makes its own widget)
                if (QWidget *widget = widgetAction->requestWidget(m_trailing)) {
                    widget->setProperty("_ng_widget_action", QVariant::fromValue<QObject *>(widgetAction));
                    layout->addWidget(widget);
                    // its menu joins it as the bar's own menus do (the hamburger menu: KHamburgerMenu opens it itself)
                    if (auto *button = qobject_cast<QToolButton *>(widget)) {
                        joinOpenedMenu(button);
                    }
                    continue;
                }
            }
            auto *button = new QToolButton(m_trailing);
            button->setDefaultAction(action);
            button->setAutoRaise(true);
            // icons, the names in the tooltips (room for the sorting); with BAR_NAMES=on those the tool bar showed with a
            // name (new folder, split) show it again. Either way they keep their pill, the others stay flat
            const bool named = action->priority() != QAction::LowPriority && !action->iconText().isEmpty();
            button->setToolButtonStyle(named && ngSetting("BAR_NAMES").toLower() == QLatin1String("on") ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
            button->setProperty("ngPill", named);
            button->setIconSize(QSize(20, 20));
            if (action->menu()) {
                button->setPopupMode(QToolButton::InstantPopup);
            }
            layout->addWidget(button);
        }
        m_trailing->setVisible(layout->count() > 0);
        applyRowHeight();
        m_trailingIconsOnly = false; // new buttons, with their names
        m_trailingOverflow = false; // (and all shown)
        QTimer::singleShot(0, this, [this] {
            fitSorting(); // the room left for the sorting changed
        });
    }

    void setLeadingActions(const QList<QAction *> &actions)
    {
        QLayout *layout = m_leading->layout();
        while (QLayoutItem *item = layout->takeAt(0)) {
            if (item->widget()) {
                item->widget()->deleteLater();
            }
            delete item;
        }
        // back and forward share one pill
        auto *navPill = new QWidget(m_leading);
        navPill->setObjectName(QStringLiteral("navPill"));
        navPill->setAttribute(Qt::WA_StyledBackground);
        navPill->setFixedHeight(32);
        auto *navLayout = new QHBoxLayout(navPill);
        navLayout->setContentsMargins(3, 3, 3, 3);
        navLayout->setSpacing(0);
        layout->addWidget(navPill);
        layout = navLayout;
        for (QAction *action : actions) {
            if (action->isSeparator()) {
                continue;
            }
            auto *button = new QToolButton(navPill);
            button->setDefaultAction(action);
            button->setAutoRaise(true);
            button->setToolButtonStyle(Qt::ToolButtonIconOnly);
            button->setIconSize(QSize(20, 20));
            if (action->menu()) {
                button->setPopupMode(QToolButton::DelayedPopup); // back and forward: hold for the history
            }
            layout->addWidget(button);
        }
        m_leading->setVisible(!actions.isEmpty());
        alignLeading();
    }

    // The sorting as a pill when everything fits on one line, else as one button with a menu
    void fitSorting()
    {
        if (!m_sortPill || !m_sortCompact || m_fitting) {
            return;
        }
        // showing or hiding the buttons below resizes this bar, which asked for this again from inside: once at a
        // time (the bar's resizeEvent only schedules it, see there)
        m_fitting = true;
        const auto done = qScopeGuard([this] {
            m_fitting = false;
        });
        const QMargins margins = layout()->contentsMargins();
        // the search box counts only while it is in this bar (the window may have moved it next to the location
        // bar); the buttons moved here from the tool bar (split, stash, the menu...) always count
        const bool ownFilter = m_filter && m_filter->parentWidget() == this && !m_filter->isHidden();
        int room = width() - margins.left() - margins.right() - (ownFilter ? 210 + layout()->spacing() : 0);
        if (m_leading->isVisible()) {
            room -= m_leading->sizeHint().width() + layout()->spacing();
        }
        if (m_ownView->isVisible()) {
            room -= m_ownView->sizeHint().width() + layout()->spacing();
        }
        if (m_paste->isVisible()) {
            room -= m_paste->sizeHint().width() + layout()->spacing();
        }
        const int trailingWidth = m_trailing->isVisible() ? m_trailing->sizeHint().width() : 0;
        if (m_trailing->isVisible()) {
            room -= trailingWidth + layout()->spacing();
        }
        // what one line needs: each widget at its width (a fixed-width gap has no size hint: its minimum width counts)
        // and the spacing between them, with a little to spare so that nothing wraps on the edge
        const int spacing = qMax(m_flow->spacing(), 6);
        int needed = 12;
        for (int i = 0; i < m_flow->count(); ++i) {
            QWidget *widget = m_flow->itemAt(i)->widget();
            if (!widget || widget == m_sortCompact) {
                continue;
            }
            // (with every name on, whatever the buttons show now: measured with the names the last pass had taken
            // away, the answer depended on that pass, which is how a bar comes to flip between two forms)
            needed += itemWidth(widget, true) + spacing;
        }
        // a margin both ways, so that a width on the edge does not flip between the two forms
        const bool wasCompact = m_sortCompact->isVisible();
        const bool compact = wasCompact ? needed + 30 > room : needed > room;
        // when narrow, the groups also sit closer and the search box is shorter
        for (const QPointer<QWidget> &gap : std::as_const(m_gaps)) {
            if (gap) {
                gap->setFixedWidth(compact ? 4 : 8);
            }
        }
        if (ownFilter) {
            m_filter->setFixedWidth(compact ? 150 : 210);
        }
        if (m_groups) {
            // narrower still: the groups button keeps only its icon (its label is in the tooltip)
            int compactNeeded = 12;
            for (int i = 0; i < m_flow->count(); ++i) {
                QWidget *widget = m_flow->itemAt(i)->widget();
                if (!widget || widget == m_sortPill || widget == m_sortCaption) {
                    continue;
                }
                const int width = m_gaps.contains(widget) ? 6 : itemWidth(widget, true);
                compactNeeded += width + spacing;
            }
            // narrower still: the buttons on the right with a name (new folder, split, stash) keep only their icon
            // too; the name stays in the tooltip. (Their width is in the room above: checked with the names on, so
            // that the names come back only when they fit)
            // (the room there is with all of them shown: while they are hidden, below, `room` counts only the menu.
            // Asked against that, the names "fitted" as soon as the buttons were hidden, which showed the buttons
            // again, which did not fit, at every pass: in a band of widths the bar flickered between the two, the
            // groups button losing and getting its name with them, 2026-12-11)
            int roomShown = room - (m_trailingOverflow ? m_trailingHiddenWidth : 0);
            const bool trailingIcons = compact && (m_trailingIconsOnly ? compactNeeded + m_trailingTextWidth + 20 > roomShown : compactNeeded > roomShown);
            if (trailingIcons != m_trailingIconsOnly) {
                const int before = m_trailing->sizeHint().width();
                for (QToolButton *button : m_trailing->findChildren<QToolButton *>(Qt::FindDirectChildrenOnly)) {
                    if (trailingIcons && button->toolButtonStyle() == Qt::ToolButtonTextBesideIcon) {
                        button->setProperty("_ng_named", true);
                        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
                    } else if (!trailingIcons && button->property("_ng_named").toBool()) {
                        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                    }
                }
                m_trailing->layout()->activate();
                if (trailingIcons) {
                    m_trailingTextWidth = before - m_trailing->sizeHint().width(); // what the names took
                    roomShown += m_trailingTextWidth; // (and gave back, for the question below)
                }
                m_trailingIconsOnly = trailingIcons;
            }
            // narrowest: the buttons on the right go but the last (the menu, where their actions are still found),
            // so that the bar stays one row and does not wrap into a jumble of buttons
            const bool overflow = trailingIcons && (m_trailingOverflow ? compactNeeded + 20 > roomShown : compactNeeded > roomShown);
            if (overflow != m_trailingOverflow) {
                const int before = m_trailing->sizeHint().width();
                const auto buttons = m_trailing->findChildren<QToolButton *>(Qt::FindDirectChildrenOnly);
                for (int i = 0; i < buttons.size(); ++i) {
                    QToolButton *button = buttons.at(i);
                    const bool last = i == buttons.size() - 1;
                    if (overflow && !last && button->isVisibleTo(m_trailing)) {
                        button->setProperty("_ng_overflow", true);
                        button->hide();
                    } else if (!overflow && button->property("_ng_overflow").toBool()) {
                        button->setProperty("_ng_overflow", false);
                        button->show();
                    }
                }
                m_trailing->layout()->activate();
                if (overflow) {
                    m_trailingHiddenWidth = before - m_trailing->sizeHint().width();
                }
                m_trailingOverflow = overflow;
            }
        }
        m_sortPill->setVisible(!compact);
        if (m_sortCaption) {
            m_sortCaption->setVisible(!compact);
        }
        m_sortCompact->setVisible(compact);
        // the window lines the bar's first item up with the navigation above: a pill (the compact sort button) with
        // the navigation's pill, the "Sort by" text with the arrow in it (see DolphinMainWindow)
        if (property("_ng_lead_pill").toBool() != compact) {
            setProperty("_ng_lead_pill", compact);
        }
        // (and if the one line is still too wide, the groups, the filters, the cards and the sorting keep only their
        // icon: fitNames(), asked by the layout when it places them, right after this)
        m_flow->invalidate();
    }

    // A widget of the bar as wide as the layout will find it; one of the four buttons that can lose their name, with
    // the name or without, whichever it shows now (the other width is remembered from when it showed it, or looked
    // at once by switching: a switch at every pass would ask for a layout pass, which would ask here again)
    QList<QToolButton *> namedButtons() const
    {
        return {m_groups.data(), m_filters.data(), m_cards.data(), qobject_cast<QToolButton *>(m_sortCompact.data())};
    }
    int itemWidth(QWidget *widget, bool withName)
    {
        auto *button = qobject_cast<QToolButton *>(widget);
        if (!button || !namedButtons().contains(button)) {
            return widget->sizeHint().expandedTo(widget->minimumSize()).boundedTo(widget->maximumSize()).width();
        }
        const char *widthKey = withName ? "_ng_width_named" : "_ng_width_icon";
        const char *forKey = withName ? "_ng_width_named_for" : "_ng_width_icon_for";
        const bool showsName = button->toolButtonStyle() != Qt::ToolButtonIconOnly;
        const QString measuredFor = button->text() + QLatin1Char('\n') + button->font().key(); // (another font: other widths)
        if (showsName != withName && button->property(forKey).toString() == measuredFor && button->property(widthKey).toInt() > 0) {
            return button->property(widthKey).toInt();
        }
        const Qt::ToolButtonStyle shown = button->toolButtonStyle();
        if (showsName != withName) {
            button->setToolButtonStyle(withName ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
        }
        const int width = button->sizeHint().expandedTo(button->minimumSize()).boundedTo(button->maximumSize()).width();
        if (showsName != withName) {
            button->setToolButtonStyle(shown);
        }
        button->setProperty(widthKey, width);
        button->setProperty(forKey, measuredFor);
        return width;
    }
    // Which of those buttons keep their name at this width of the bar's flow: all of them while the line fits; in the
    // narrow form the groups, the filters, the cards and the sorting lose it one after the other until it does
    // (their names are in the tooltips). Asked by the layout as it places them (NgFlowLayout::beforeLayout).
    QList<QToolButton *> bareAt(int room)
    {
        const QList<QToolButton *> named = namedButtons();
        const bool compact = m_sortCompact && !m_sortCompact->isHidden();
        int line = -4; // (m_flow's spacing)
        for (int i = 0; i < m_flow->count(); ++i) {
            QWidget *widget = m_flow->itemAt(i)->widget();
            if (widget && !widget->isHidden()) {
                line += itemWidth(widget, true) + 4;
            }
        }
        QList<QToolButton *> bare;
        if (compact) {
            for (QToolButton *button : named) {
                if (line <= room) {
                    break;
                }
                if (button && !button->isHidden()) {
                    line -= itemWidth(button, true) - itemWidth(button, false);
                    bare.append(button);
                }
            }
        }
        return bare;
    }
    void fitNames(int room)
    {
        const QList<QToolButton *> named = namedButtons();
        const QList<QToolButton *> bare = bareAt(room);
        for (QToolButton *button : named) {
            if (!button) {
                continue;
            }
            const Qt::ToolButtonStyle wanted = bare.contains(button) ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon;
            if (button->toolButtonStyle() == wanted) {
                continue;
            }
            if (wanted == Qt::ToolButtonIconOnly && (button->toolTip().isEmpty() || button->property("_ng_tip_is_text").toBool())) {
                button->setToolTip(button->text());
                button->setProperty("_ng_tip_is_text", true);
            }
            button->setToolButtonStyle(wanted);
        }
    }

    // the paste button: shown while files (not text, not a web address) wait in the clipboard and this folder takes them
    void updatePaste()
    {
        const QMimeData *data = QGuiApplication::clipboard()->mimeData();
        bool show = false;
        if (m_view && !m_recentBar && data && data->hasUrls()) {
            const QList<QUrl> urls = KUrlMimeData::urlsFromMimeData(data);
            show = !urls.isEmpty() && std::none_of(urls.cbegin(), urls.cend(), [](const QUrl &url) {
                return url.scheme().startsWith(QLatin1String("http"));
            });
            if (show) {
                const QPair<bool, QString> info = m_view->pasteInfo();
                show = info.first;
                m_paste->setText(info.second);
                // what would come: the names (ten at most) and the folder they come from
                const QString what = KIO::isClipboardDataCut(data) ? ngTr("Move here the files you cut (Ctrl+V)", "Sposta qui i file tagliati (Ctrl+V)")
                                                                   : ngTr("Copy here the files you copied (Ctrl+V)", "Copia qui i file copiati (Ctrl+V)");
                QString tip = QStringLiteral("<b>%1</b>").arg(what.toHtmlEscaped());
                const QUrl from = urls.first().adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash);
                const bool oneFolder = std::all_of(urls.cbegin(), urls.cend(), [&from](const QUrl &url) {
                    return url.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash) == from;
                });
                if (oneFolder) {
                    const QString place = from.isLocalFile() ? from.toLocalFile() : from.toDisplayString();
                    tip += QStringLiteral("<br>") + ngTr("from %1", "da %1").arg(place).toHtmlEscaped();
                }
                const int shown = qMin<int>(10, urls.size());
                for (int i = 0; i < shown; ++i) {
                    const QString name = urls.at(i).fileName().isEmpty() ? urls.at(i).toDisplayString() : urls.at(i).fileName();
                    tip += QStringLiteral("<br>• ") + name.toHtmlEscaped();
                }
                if (urls.size() > shown) {
                    const int more = urls.size() - shown;
                    tip += QStringLiteral("<br>") + ngTrn(more, "and %1 more", "and %1 more", "e altro %1", "e altri %1").arg(more).toHtmlEscaped();
                }
                m_paste->setToolTip(tip);
            }
        }
        // (its own state, not the bar's: the clipboard emptied while the bar was hidden left the button shown)
        if (show == m_paste->isHidden()) {
            m_paste->setVisible(show);
            applyRowHeight(); // (as tall as the row: made before the bar knew its height)
            fitSorting();
        }
    }

    void updateOwnView()
    {
        const bool show = m_view && m_view->ngFolderHasOwnView();
        if (show != m_ownView->isVisible()) {
            m_ownView->setVisible(show);
            fitSorting();
        }
    }

    // the buttons are shorter than the pill of the sorting beside them: centred on the first line of the bar
    void alignLeading()
    {
        int line = 0, button = 0;
        for (int i = 0; i < m_flow->count(); ++i) {
            if (QWidget *widget = m_flow->itemAt(i)->widget()) {
                line = qMax(line, widget->sizeHint().height());
            }
        }
        if (auto *pill = m_leading->findChild<QWidget *>(QStringLiteral("navPill"))) {
            button = pill->height();
        }
        m_leadingLayout->setContentsMargins(0, qMax(0, (line - button) / 2), 4, 0);
    }

private:
    void rebuild()
    {
        while (QLayoutItem *item = m_flow->takeAt(0)) {
            if (item->widget()) {
                item->widget()->hide();
                item->widget()->deleteLater(); // a button may be in the middle of its own click
            }
            delete item;
        }
        if (onFiltersChanged) {
            onFiltersChanged(); // the sidebar section mirrors the filters
        }
        m_sortPill = nullptr;
        m_sortCaption = nullptr;
        m_sortCompact = nullptr;
        m_recentMore = nullptr;
        m_flow->setOptional({}, nullptr, 0, {});
        m_recentKindChips.clear();
        m_recentKindActions.clear();
        m_gaps.clear();
        QTimer::singleShot(0, this, [this] {
            applyRowHeight(); // (here: the build below returns early in some views)
            alignLeading();
            updateOwnView(); // (the view saves its properties after it changes: looked at a moment later)
            updatePaste();
            fitSorting();
            if (m_recentBar) {
                m_flow->invalidate(); // (measured again now that the words have their style)
            }
        });
        if (!m_view) {
            m_flow->invalidate();
            return;
        }
        // The list of what happened lately in its own view (NgRecentView): there is nothing to sort, group or lay
        // out. In the place of all that, well in sight, what to see: everything that was made or changed, only
        // what is new, only what was modified, or what was only opened
        m_recentBar = recentStory();
        if (m_recentBar) {
            auto *recentView = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly);
            const int events = m_view->property("_ng_recent_events").toInt();
            const int kinds = m_view->property("_ng_recent_kinds").toInt();
            const int who = m_view->property("_ng_recent_who").toInt() == 0 ? 1 : m_view->property("_ng_recent_who").toInt();
            auto choose = [this, who](int newEvents, int newKinds, int newWho = 0) {
                newWho = newWho == 0 ? who : newWho;
                m_view->setProperty("_ng_recent_events", newEvents);
                m_view->setProperty("_ng_recent_kinds", newKinds);
                m_view->setProperty("_ng_recent_who", newWho);
                if (auto *view = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly)) {
                    view->setFilters(newEvents, newKinds, newWho);
                }
                rebuild();
            };
            // Words, no frames: "Everything" clears; then what happened, by whom, and the kinds of file one looks
            // for most; the other kinds in a menu
            auto word = [this](const QString &text, bool on) {
                auto *chip = new NgWordChip(text, this);
                chip->setChecked(on);
                m_flow->addWidget(chip);
                return chip;
            };
            auto separator = [this] {
                m_flow->addWidget(new NgWordSeparator(this));
            };
            m_sortPill = nullptr;
            connect(word(ngTr("Everything", "Tutto"), events == 0 && kinds == 0), &QAbstractButton::clicked, this, [choose] {
                choose(0, 0);
            });
            separator();
            const struct {
                int bit;
                QString text;
            } happened[] = {{1, ngTrc("files that were", "Created", "Creati")}, {2, ngTrc("files that were", "Modified", "Modificati")}, {4, ngTrc("files that were", "Opened", "Aperti")}};
            for (const auto &one : happened) {
                const int bit = one.bit;
                connect(word(one.text, events & bit), &QAbstractButton::clicked, this, [choose, events, kinds, bit] {
                    choose(events ^ bit, kinds);
                });
            }
            separator();
            // by whom: the user, or things that work on their own (a synchronisation, an updater, the desktop's own
            // services; ng-fsevents tells them apart). One of the two is always on
            connect(word(ngTr("By me", "Da me"), who & 1), &QAbstractButton::clicked, this, [choose, events, kinds, who] {
                choose(events, kinds, (who ^ 1) == 0 ? 2 : (who ^ 1));
            });
            connect(word(ngTr("By others", "Da altri"), who & 2), &QAbstractButton::clicked, this, [choose, events, kinds, who] {
                choose(events, kinds, (who ^ 2) == 0 ? 1 : (who ^ 2));
            });
            separator();
            const QString labels[NgKind::CategoryCount] = {ngTr("Folders", "Cartelle"),       ngTr("Images", "Immagini"),          ngTr("Documents", "Documenti"),
                                                           ngTr("Spreadsheets", "Fogli"),     ngTr("Archives", "Archivi"),         ngTr("Audio and video", "Audio e video"),
                                                           ngTr("Code and data", "Codice e dati"), ngTr("Packages", "Pacchetti"), ngTr("Other", "Altro")};
            // The kinds one looks for most: words, shown while the bar has the room on one line (see NgFlowLayout::setOptional)
            const QList<NgKind::Category> frequent{NgKind::Document, NgKind::Sheet, NgKind::Image, NgKind::Folder};
            m_recentKindChips.clear();
            m_recentKindActions.clear();
            for (const NgKind::Category category : frequent) {
                const int bit = 1 << int(category);
                NgWordChip *chip = word(labels[category], kinds & bit);
                chip->ensurePolished();
                m_recentKindChips.append(chip);
                connect(chip, &QAbstractButton::clicked, this, [choose, events, kinds, bit] {
                    choose(events, kinds ^ bit);
                });
            }
            // the kinds asked for less often (and those that found no room): a menu of boxes, which says on its button
            // what is chosen
            const QList<NgKind::Category> rare = frequent + QList<NgKind::Category>{NgKind::Archive, NgKind::Media, NgKind::Data, NgKind::Package, NgKind::Other};
            auto *more = new QToolButton(this);
            more->setAutoRaise(true);
            more->setProperty("ngPill", true);
            more->setToolButtonStyle(Qt::ToolButtonTextOnly);
            more->setPopupMode(QToolButton::InstantPopup);
            m_recentMore = more;
            QStringList titles{ngTr("Other kinds", "Altri tipi"), ngTr("Other kinds: %1", "Altri tipi: %1").arg(9)};
            for (const NgKind::Category category : rare) {
                titles.append(labels[category]);
            }
            auto *menu = new NgStayMenu(more);
            for (const NgKind::Category category : rare) {
                const int bit = 1 << int(category);
                QAction *action = menu->addAction(labels[category]);
                action->setCheckable(true);
                action->setChecked(kinds & bit);
                // (no rebuild of the bar here: the menu would go with it. The view is told, the button says what is on)
                connect(action, &QAction::toggled, this, [this, more, bit](bool on) {
                    const int now = on ? (m_view->property("_ng_recent_kinds").toInt() | bit) : (m_view->property("_ng_recent_kinds").toInt() & ~bit);
                    m_view->setProperty("_ng_recent_kinds", now);
                    if (auto *view = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly)) {
                        view->setFilters(m_view->property("_ng_recent_events").toInt(), now, m_view->property("_ng_recent_who").toInt());
                    }
                    more->setText(recentMoreTitle());
                    more->setChecked(false);
                });
                if (frequent.contains(category)) {
                    m_recentKindActions.append(action);
                }
            }
            more->setMenu(menu);
            menuButton(more);
            m_flow->addWidget(more);
            // (its room: with the longest title it can take, measured with its menu on, the arrow being part of it)
            more->ensurePolished();
            int moreWidth = 0;
            for (const QString &title : std::as_const(titles)) {
                more->setText(title);
                moreWidth = qMax(moreWidth, more->sizeHint().width());
            }
            {
                QList<QWidget *> chips;
                for (const QPointer<QWidget> &chip : std::as_const(m_recentKindChips)) {
                    chips.append(chip);
                }
                m_recentFit = chips.size();
                // (the boxes at once, so that a kind is never without both its word and its box, a review's
                // finding; the title a moment later: it changes the button's width, not from inside the pass)
                m_flow->setOptional(chips, more, moreWidth, [this](int fit) {
                    m_recentFit = fit;
                    for (int i = 0; i < m_recentKindActions.size(); ++i) {
                        if (m_recentKindActions.at(i)) {
                            m_recentKindActions.at(i)->setVisible(i >= fit);
                        }
                    }
                    QTimer::singleShot(0, this, [this] {
                        applyRecentFit();
                    });
                });
            }
            applyRecentFit();
            // (the words of "Everything" and the rest follow what the menu did when it closes)
            connect(menu, &QMenu::aboutToHide, this, [this, kinds] {
                if (m_view && m_view->property("_ng_recent_kinds").toInt() != kinds) {
                    QTimer::singleShot(0, this, [this] {
                        rebuild();
                    });
                }
            });
            const int present = 0;
            Q_UNUSED(present)
            // the sidebar's filters show that view's kinds and numbers, which come a moment after the list (and its
            // operations' files after that): they follow what it reads
            if (recentView && recentView != m_recentWatched) {
                m_recentWatched = recentView;
                connect(recentView, &NgRecentView::contentChanged, this, [this] {
                    if (m_recentBar && onFiltersChanged) {
                        onFiltersChanged();
                    }
                });
            } else if (!recentView && !m_recentRetry) {
                // (the view is made a moment after the list is entered)
                m_recentRetry = true;
                QTimer::singleShot(250, this, [this] {
                    m_recentRetry = false;
                    if (recentStory()) {
                        rebuild();
                    }
                });
            }
            m_flow->invalidate();
            return;
        }
        const bool list = m_view->viewMode() == DolphinView::DetailsView;

        // ---- sorting
        caption(i18nc("@action:inmenu View", "Sort By"));
        m_sortCaption = m_flow->itemAt(m_flow->count() - 1)->widget();
        QList<QByteArray> roles = m_view->visibleRoles();
        roles.removeAll("text");
        roles.prepend("text");
        // the usual ones are always there, whatever the view shows (the cards list only the name)
        for (const char *usual : {"modificationtime", "creationtime", "size", "type"}) {
            if (!roles.contains(usual)) {
                roles.append(usual);
            }
        }
        const QList<KFileItemModel::RoleInfo> rolesInfo = KFileItemModel::rolesInformation();
        const QByteArray sortRole = m_view->sortRole();
        // one pill holding every choice, the current one raised inside it (a segmented control)
        auto *pill = new QWidget(this);
        pill->setObjectName(QStringLiteral("sortPill"));
        pill->setAttribute(Qt::WA_StyledBackground);
        auto *segments = new QHBoxLayout(pill);
        segments->setContentsMargins(3, 0, 3, 0); // (as tall as the bar's other buttons)
        segments->setSpacing(1);
        m_flow->addWidget(pill);
        for (const QByteArray &role : std::as_const(roles)) {
            QString text = QString::fromLatin1(role);
            for (const KFileItemModel::RoleInfo &info : rolesInfo) {
                if (info.role == role) {
                    text = info.translation;
                    break;
                }
            }
            QToolButton *button = chip(text, role == sortRole);
            m_flow->removeWidget(button);
            button->setParent(pill);
            segments->addWidget(button);
            if (role == sortRole) {
                button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
                const bool ascending = m_view->sortOrder() == Qt::AscendingOrder;
                button->setIcon(QIcon::fromTheme(ascending ? QStringLiteral("view-sort-ascending") : QStringLiteral("view-sort-descending")));
            }
            connect(button, &QToolButton::clicked, this, [this, role] {
                if (m_view->sortRole() == role) {
                    m_view->setSortOrder(m_view->sortOrder() == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder);
                } else {
                    m_view->setSortRole(role);
                }
            });
        }

        m_sortPill = pill;
        {
            // when the window is narrow the pill gives way to one button with the same choices in a menu
            // (see fitSorting); the current one and the direction are in its label
            QString current = QString::fromLatin1(sortRole);
            for (const KFileItemModel::RoleInfo &info : rolesInfo) {
                if (info.role == sortRole) {
                    current = info.translation;
                }
            }
            const bool ascending = m_view->sortOrder() == Qt::AscendingOrder;
            auto *compact = new QToolButton(this);
            compact->setProperty("ngPill", true); // (on the veil, as the other buttons of the bar)
            compact->setAutoRaise(true);
            compact->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            compact->setIcon(QIcon::fromTheme(ascending ? QStringLiteral("view-sort-ascending") : QStringLiteral("view-sort-descending")));
            compact->setText(ngTr("Sort: %1", "Ordina: %1").arg(current));
            compact->setPopupMode(QToolButton::InstantPopup);
            auto *menu = new QMenu(compact);
            auto *byGroup = new QActionGroup(menu);
            for (const QByteArray &role : std::as_const(roles)) {
                QString text = QString::fromLatin1(role);
                for (const KFileItemModel::RoleInfo &info : rolesInfo) {
                    if (info.role == role) {
                        text = info.translation;
                    }
                }
                QAction *action = menu->addAction(text);
                action->setCheckable(true);
                action->setChecked(role == sortRole);
                byGroup->addAction(action);
                connect(action, &QAction::triggered, this, [this, role] {
                    m_view->setSortRole(role);
                });
            }
            menu->addSeparator();
            auto *orderGroup = new QActionGroup(menu);
            const std::pair<QString, Qt::SortOrder> orders[] = {{ngTr("Ascending", "Crescente"), Qt::AscendingOrder}, {ngTr("Descending", "Decrescente"), Qt::DescendingOrder}};
            for (const auto &[text, order] : orders) {
                QAction *action = menu->addAction(QIcon::fromTheme(order == Qt::AscendingOrder ? QStringLiteral("view-sort-ascending") : QStringLiteral("view-sort-descending")), text);
                action->setCheckable(true);
                action->setChecked(m_view->sortOrder() == order);
                orderGroup->addAction(action);
                const Qt::SortOrder chosen = order;
                connect(action, &QAction::triggered, this, [this, chosen] {
                    m_view->setSortOrder(chosen);
                });
            }
            compact->setMenu(menu);
            menuButton(compact);
            compact->hide(); // until fitSorting() decides
            m_flow->addWidget(compact);
            m_sortCompact = compact;
        }
        {
            // fully rounded ends: the radius is half the height (a larger one would switch the rounding off)
            const QString ink = ngIsDark(QApplication::palette()) ? QStringLiteral("255, 255, 255") : QStringLiteral("0, 0, 0");
            const int row = m_rowHeight > 20 ? m_rowHeight : window() ? window()->property("_ng_row_height").toInt() : 0;
            // the selected segment stands inside the pill with 2 px of the pill all round it, as the current tab in the
            // title row does (filling the pill's whole height it met its edge, and on the first segment stood over it)
            const int outer = row > 20 ? row : (pill->findChild<QToolButton *>() ? pill->findChild<QToolButton *>()->sizeHint().height() : 24) + 6;
            const int inner = outer - 6;
            pill->setStyleSheet(QStringLiteral("QWidget#sortPill { background: rgba(%1, %4); border: %5; border-radius: %2px; }"
                                               "QToolButton { border-radius: %3px; padding: 2px 11px; }")
                                    .arg(ngAurora() ? (ngIsDark(QApplication::palette()) ? QStringLiteral("255, 255, 255") : ngAuroraFrostRgb()) : ink)
                                    .arg(outer / 2 - 1) // (below half the height: a larger radius switches the rounding off)
                                    .arg(inner / 2 - 1)
                                    .arg(ngAurora() ? QString::number(ngAuroraVeil(ngIsDark(palette()), true).alphaF(), 'f', 3) : QStringLiteral("0.05"),
                                         ngAurora() ? QStringLiteral("1px solid transparent") : QStringLiteral("1px solid rgba(%1, 0.09)").arg(ink)));
        }

        // ---- groups: none, by date (modified or created), by kind, by size (Dolphin's "Group By", at hand); right after
        // the sorting, which the groups follow
        {
            auto *groupsGap = new QWidget(this);
            groupsGap->setFixedWidth(8); // (the same air as between Groups, Cards and Filters)
            m_flow->addWidget(groupsGap); // (close to the sorting: not one of the wide gaps between the parts of the bar)
            auto *groups = new QToolButton(this);
            groups->setProperty("ngPill", true);
            groups->setAutoRaise(true);
            groups->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            groups->setIcon(QIcon::fromTheme(QStringLiteral("view-group")));
            groups->setPopupMode(QToolButton::InstantPopup);
            const bool grouped = m_view->groupedSorting();
            // an empty raw role: the groups follow whatever the folder is sorted by ("dynamic")
            const QByteArray role = grouped ? m_view->rawGroupRole() : QByteArray();
            const bool dynamicGroups = grouped && role.isEmpty();
            groups->setCheckable(true);
            groups->setChecked(grouped);
            auto *groupMenu = new QMenu(groups);
            auto *groupActions = new QActionGroup(groupMenu);
            QString currentGroup = ngTr("None", "Nessuno");
            const QList<std::tuple<QByteArray, QString, QString>> choices{
                {QByteArray(), ngTr("None", "Nessuno"), QStringLiteral("view-list-details")},
                {QByteArrayLiteral("@sort"), ngTr("Like the sorting (dynamic)", "Come l'ordinamento (dinamici)"), QStringLiteral("view-sort")},
                {QByteArrayLiteral("modificationtime"), ngTr("Date modified", "Data di modifica"), QStringLiteral("view-calendar-day")},
                {QByteArrayLiteral("creationtime"), ngTr("Date created", "Data di creazione"), QStringLiteral("view-calendar")},
                {QByteArrayLiteral("type"), ngTr("Type", "Tipo"), QStringLiteral("view-media-genre")},
                {QByteArrayLiteral("size"), ngTr("Size", "Dimensione"), QStringLiteral("kt-check-data")},
            };
            for (const auto &[choiceRole, label, icon] : choices) {
                QAction *action = groupMenu->addAction(QIcon::fromTheme(icon), label);
                action->setCheckable(true);
                const bool isDynamic = choiceRole == "@sort";
                const bool isCurrent = choiceRole.isEmpty() ? !grouped : isDynamic ? dynamicGroups : (grouped && role == choiceRole);
                action->setChecked(isCurrent);
                groupActions->addAction(action);
                if (isCurrent) {
                    currentGroup = isDynamic ? ngTr("dynamic", "dinamici") : label;
                }
                if (isDynamic) {
                    action->setToolTip(ngTr("The groups follow the sorting: periods by date, letters by name, kinds by type, sizes by size",
                                            "I gruppi seguono l'ordinamento: periodi per data, lettere per nome, tipi per tipo, taglie per dimensione"));
                    groupMenu->addSeparator();
                }
                connect(action, &QAction::triggered, this, [this, choiceRole] {
                    if (choiceRole.isEmpty()) {
                        m_view->setGroupedSorting(false);
                    } else if (choiceRole == "@sort") {
                        // dynamic: no group role of its own, so the groups are made from the sort role, whatever it is
                        m_view->setGroupedSorting(true);
                        m_view->setGroupRole(QByteArray());
                    } else {
                        // the groups come in the order of the sorting: sorted by something else, the same date would
                        // be split all over the folder. Group by a date: newest first; by kind or size: by that
                        m_view->setSortRole(choiceRole);
                        if (choiceRole.endsWith("time")) {
                            m_view->setSortOrder(Qt::DescendingOrder);
                        }
                        m_view->setGroupedSorting(true);
                        m_view->setGroupRole(choiceRole);
                    }
                    QTimer::singleShot(0, this, [this] {
                        rebuild(); // the label says the new choice
                    });
                });
            }
            // folders as items like the files (each in the group of its size, date...), or first as Dolphin keeps them
            groupMenu->addSeparator();
            QAction *foldersWithFiles = groupMenu->addAction(ngTr("Folders with the files", "Cartelle insieme ai file"));
            foldersWithFiles->setCheckable(true);
            foldersWithFiles->setChecked(ngSetting("GROUPS_FOLDERS").toLower() != QLatin1String("first"));
            foldersWithFiles->setEnabled(grouped);
            foldersWithFiles->setToolTip(ngTr("In groups, each folder goes where its own size, date or name puts it, not first",
                                              "Nei gruppi ogni cartella va dove la mettono la sua dimensione, data o nome, non per prima"));
            connect(foldersWithFiles, &QAction::toggled, this, [](bool on) {
                setNgSetting("GROUPS_FOLDERS", on ? QString() : QStringLiteral("first"));
                ngSettingsInvalidate();
            });
            groups->setMenu(groupMenu);
            menuButton(groups);
            groups->setText(ngTr("Groups: %1", "Gruppi: %1").arg(currentGroup));
            groups->setToolTip(groups->text());
            m_flow->addWidget(groups);
            m_groups = groups;
        }

        // ---- the view: one button, one list. The three cards (Tessera, Scheda, Dossier), the list, the Details view
        // with its columns and the icons are alternatives of one choice: the label says which is shown, a click goes to
        // the next, the menu picks any. The folder's own choice (cards' look, columns) as before
        {
            auto *spacer = new QWidget(this);
            spacer->setFixedWidth(8);
            m_flow->addWidget(spacer);
            m_gaps.append(spacer);
            const bool cardsOn = m_view->viewMode() == DolphinView::CardsView;
            struct ViewChoice {
                QString label;
                const char *icon;
                DolphinView::Mode mode;
                int look; // the cards: 0 Tessera, 1 Scheda, 2 Dossier; else -1
                int columns; // the list: 1 with columns (Details), 0 without; else -1
                int tiles; // the icons: 1 Dolphin NG's tiles, 0 classic; else -1
            };
            QList<ViewChoice> choices{{ngTr("Tile", "Tessera"), "view-grid", DolphinView::CardsView, 0, -1, -1},
                                      {ngTr("Card", "Scheda"), "view-grid", DolphinView::CardsView, 1, -1, -1},
                                      {QStringLiteral("Dossier"), "view-grid", DolphinView::CardsView, 2, -1, -1},
                                      {ngTr("List", "Lista"), "view-list-details", DolphinView::DetailsView, -1, 0, -1}};
            if (ngNoIcons()) { // (columns over the drawn rows only: with the icons the list is Dolphin's own)
                choices.append({ngTr("Details", "Dettagli"), "view-list-tree", DolphinView::DetailsView, -1, 1, -1});
            }
            choices.append({ngTr("Icons", "Icone"), "view-list-icons", DolphinView::IconsView, -1, -1, 1});
            choices.append({ngTr("Classic icons", "Icone classiche"), "view-list-icons", DolphinView::IconsView, -1, -1, 0});
            auto isCurrent = [this](const ViewChoice &choice) {
                if (m_view->viewMode() != choice.mode) {
                    return false;
                }
                if (choice.look >= 0) {
                    return m_view->ngCardLook() == choice.look;
                }
                if (choice.columns >= 0) {
                    return !ngNoIcons() || m_view->ngColumnsShown() == (choice.columns == 1);
                }
                return choice.tiles < 0 || ngTiles() == (choice.tiles == 1);
            };
            int current = 0;
            for (int i = 0; i < choices.size(); ++i) {
                if (isCurrent(choices.at(i))) {
                    current = i;
                    break;
                }
            }
            auto apply = [this](const ViewChoice &choice) {
                if (choice.look >= 0) {
                    m_view->ngSetCardLook(choice.look); // this folder's own look (the default one is in the settings)
                }
                if (choice.tiles >= 0 && ngTiles() != (choice.tiles == 1)) {
                    setNgSetting("TILES", choice.tiles == 1 ? QString() : QStringLiteral("off"));
                    ngSettingsInvalidate();
                }
                if (choice.columns >= 0 && ngNoIcons() && m_view->ngColumnsShown() != (choice.columns == 1)) {
                    m_view->ngSetColumnsShown(choice.columns == 1); // the folder's own choice
                }
                if (m_view->viewMode() != choice.mode) {
                    if (choice.mode == DolphinView::CardsView) {
                        m_modeBeforeCards = m_view->viewMode();
                    }
                    m_view->setViewMode(choice.mode);
                } else {
                    rebuild();
                }
            };
            auto *cards = new QToolButton(this);
            cards->setProperty("ngPill", true);
            cards->setAutoRaise(true);
            cards->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            cards->setIcon(QIcon::fromTheme(QLatin1String(choices.at(current).icon), QIcon::fromTheme(QStringLiteral("view-list-icons"))));
            // (not a lit toggle: its label says the view, and it lights only under the pointer and while pressed, as
            // Filters does)
            cards->setPopupMode(QToolButton::MenuButtonPopup);
            cards->setText(ngTr("View: %1", "Vista: %1").arg(choices.at(current).label));
            m_cards = cards;
            cards->setToolTip(ngTr("A click goes to the next view; the arrow picks one (cards, list, Details, icons).",
                                   "Un clic passa alla vista seguente; la freccia ne sceglie una (card, lista, dettagli, icone)."));
            auto *menu = new QMenu(cards);
            auto *group = new QActionGroup(menu);
            for (int i = 0; i < choices.size(); ++i) {
                const ViewChoice choice = choices.at(i);
                if (i == 3) {
                    menu->addSeparator(); // (the cards above, the other views below)
                }
                QAction *action = menu->addAction(QIcon::fromTheme(QLatin1String(choice.icon)), choice.label);
                action->setCheckable(true);
                action->setChecked(i == current);
                group->addAction(action);
                connect(action, &QAction::triggered, this, [apply, choice] {
                    apply(choice);
                });
            }
            if (cardsOn) {
                // the cards' own option: how wide they are
                menu->addSeparator();
                auto *fit = new QActionGroup(menu);
                const QString fits[] = {ngTr("Fixed-size cards", "Card di misura fissa"), ngTr("Fill the row", "Riempi la riga")};
                for (int i = 0; i < 2; ++i) {
                    QAction *action = menu->addAction(fits[i]);
                    action->setCheckable(true);
                    action->setChecked(ngCardsStretch() == (i == 1));
                    fit->addAction(action);
                    connect(action, &QAction::triggered, this, [i] {
                        setNgSetting("CARDS_FIT", i == 1 ? QStringLiteral("stretch") : QString());
                        ngSettingsInvalidate();
                    });
                }
                // the look chosen here is this folder's own; the default one is for every folder that has none
                menu->addSeparator();
                QAction *everywhere = menu->addAction(QIcon::fromTheme(QStringLiteral("folder-copy")), ngTr("Use this look in every folder", "Usa questo aspetto in tutte le cartelle"));
                connect(everywhere, &QAction::triggered, this, [this] {
                    m_view->ngSetCardLook(m_view->ngCardLook(), true);
                    rebuild();
                });
                if (m_view->ngFolderHasOwnCardLook()) {
                    const QString lookNames[] = {ngTr("Tile", "Tessera"), ngTr("Card", "Scheda"), QStringLiteral("Dossier")};
                    QAction *back = menu->addAction(QIcon::fromTheme(QStringLiteral("edit-undo")),
                                                    ngTr("Back to the default look (%1)", "Torna all'aspetto predefinito (%1)").arg(lookNames[int(ngCardStyle())]));
                    connect(back, &QAction::triggered, this, [this] {
                        m_view->ngSetCardLook(-1);
                        rebuild();
                    });
                }
            }
            cards->setMenu(menu);
            menuButton(cards);
            // a click: the next view of the list
            connect(cards, &QToolButton::clicked, this, [apply, choices, current] {
                apply(choices.at((current + 1) % choices.size()));
            });
            m_flow->addWidget(cards);
        }

        // ---- filters
        if (m_total == 0 || m_total > 4000) {
            m_flow->invalidate();
            return;
        }
        auto *gap = new QWidget(this);
        gap->setFixedWidth(8);
        m_flow->addWidget(gap);
        m_gaps.append(gap);

        // one button that opens a menu with the filters; its label says which one is active
        auto *button = new QToolButton(this);
        button->setAutoRaise(true);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setIcon(QIcon::fromTheme(QStringLiteral("view-filter")));
        button->setPopupMode(QToolButton::InstantPopup);
        button->setCheckable(true);
        button->setChecked(m_active != All); // highlighted while something is filtered out
        auto *menu = new QMenu(button);
        auto *group = new QActionGroup(menu);
        QString current = ngTr("All", "Tutti");
        auto entry = [&](const QString &label, int number, int what) {
            QAction *action = menu->addAction(QStringLiteral("%1\t%2").arg(label).arg(number));
            action->setCheckable(true);
            action->setChecked(m_active == what);
            group->addAction(action);
            if (m_active == what) {
                current = label;
            }
            connect(action, &QAction::triggered, this, [this, what] {
                setFilter(what); // ("Yours" and "Automatic" are not kinds of file: they open the other recent list)
            });
        };
        for (const FilterEntry &filter : filters()) {
            if (filter.id == NgKind::Folder) {
                menu->addSeparator(); // after "Tutti" and "File" come the kinds
            }
            entry(filter.label, filter.count, filter.id);
            menu->actions().constLast()->setIcon(QIcon::fromTheme(filter.icon));
        }
        button->setMenu(menu);
        menuButton(button);
        button->setText(ngTr("Filters: %1", "Filtri: %1").arg(current));
        button->setProperty("ngPill", true);
        m_filters = button;
        m_flow->addWidget(button);
        if (m_active != All) {
            // a filter is on: a small cross inside the button, after its arrow, takes it off (back to every item)
            // without opening the menu
            button->setProperty("ngClearable", true);
            auto *clear = new NgPillCross(button);
            clear->setToolTip(ngTr("Remove the filter: show every item", "Togli il filtro: mostra tutti gli elementi"));
            clear->setAccessibleName(ngTr("Remove the filter", "Togli il filtro"));
            connect(clear, &QAbstractButton::clicked, this, [this] {
                setActive(All);
            });
            // kept at the button's right end, vertically centred, whatever its size
            auto place = [button, clear] {
                const int side = 18;
                clear->setGeometry(button->width() - side - 7, (button->height() - side) / 2, side, side);
            };
            new NgResizeFollow(button, place);
            place();
        }



        if (!list) {
            m_flow->invalidate();
            return;
        }
        // row style: cards or open rows; the choice is remembered
        const bool open = ngRowStyle() == NgRowStyle::Open;
        auto *rows = new QToolButton(this);
        rows->setProperty("ngPill", true);
        rows->setAutoRaise(true);
        rows->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        rows->setIcon(QIcon::fromTheme(open ? QStringLiteral("view-list-text") : QStringLiteral("view-list-details")));
        rows->setText(open ? ngTr("Rows: open", "Righe: aperte") : ngTr("Rows: cards", "Righe: schede"));
        connect(rows, &QToolButton::clicked, this, [this, open] {
            setNgRowStyle(open ? NgRowStyle::Card : NgRowStyle::Open);
            const QList<QGraphicsView *> graphicsViews = m_view->findChildren<QGraphicsView *>();
            for (QGraphicsView *graphicsView : graphicsViews) {
                graphicsView->viewport()->update();
            }
            rebuild();
        });
        m_flow->addWidget(rows);

        // columns of attributes after the name (drawn rows only): on or off, and which ones. Their order and widths are
        // the header's (drag a column header to move it); the choice is the folder's, as Dolphin keeps it
        if (ngNoIcons()) {
            const bool on = m_view->ngColumnsShown();
            auto *columns = new QToolButton(this);
            columns->setProperty("ngPill", true);
            columns->setAutoRaise(true);
            columns->setCheckable(true);
            columns->setChecked(on);
            columns->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            columns->setIcon(QIcon::fromTheme(QStringLiteral("view-split-left-right"), QIcon::fromTheme(QStringLiteral("view-list-details"))));
            columns->setText(ngTr("Columns", "Colonne"));
            columns->setPopupMode(QToolButton::InstantPopup);
            auto *menu = new QMenu(columns);
            QAction *show = menu->addAction(ngTr("Show columns", "Mostra le colonne"));
            show->setCheckable(true);
            show->setChecked(on);
            connect(show, &QAction::toggled, this, [this](bool checked) {
                m_view->ngSetColumnsShown(checked); // this folder's own choice, as the view menu's Details
                QTimer::singleShot(0, this, [this] {
                    rebuild();
                });
            });
            // comfortable rows (the name over its type, the small tile) or compact (one line, as low as the text)
            QAction *compact = menu->addAction(ngTr("Compact rows", "Righe compatte"));
            compact->setCheckable(true);
            compact->setChecked(ngDetailsCompact());
            compact->setEnabled(on);
            connect(compact, &QAction::toggled, this, [this](bool checked) {
                setNgSetting("DETAILS_DENSITY", checked ? QStringLiteral("compact") : QString());
                ngSettingsInvalidate();
                QTimer::singleShot(0, this, [this] {
                    rebuild();
                });
            });
            // plain rows (the file's own icon, nothing around the row: the default) or the tiles and coloured rows
            QAction *tiles = menu->addAction(ngTr("Tiles and coloured rows", "Piastrelle e righe colorate"));
            tiles->setCheckable(true);
            tiles->setChecked(!ngDetailsPlain());
            tiles->setEnabled(on);
            connect(tiles, &QAction::toggled, this, [this](bool checked) {
                setNgSetting("DETAILS_LOOK", checked ? QStringLiteral("tiles") : QString());
                ngSettingsInvalidate();
                QTimer::singleShot(0, this, [this] {
                    rebuild();
                });
            });
            menu->addSeparator();
            // the general attributes (size, dates, type, tags...) in the menu itself; those of documents, images,
            // audio, video and the rest in a submenu each, which says how many of its columns are on (one long list
            // ran past the screen, and its first opening did not even scroll)
            const QList<QByteArray> visible = m_view->visibleRoles();
            QHash<QString, QMenu *> groups;
            QHash<QString, int> groupOn;
            const auto infos = KFileItemModel::rolesInformation();
            for (const KFileItemModel::RoleInfo &info : infos) {
                if (info.role == "text" || info.group.isEmpty()) {
                    continue;
                }
                if (!groups.contains(info.group)) {
                    groups.insert(info.group, nullptr);
                }
                if (visible.contains(info.role)) {
                    ++groupOn[info.group];
                }
            }
            QAction *groupsAt = menu->addSeparator(); // the submenus go below the general attributes
            for (const KFileItemModel::RoleInfo &info : infos) {
                if (!info.group.isEmpty() && !groups.value(info.group)) {
                    const int count = groupOn.value(info.group);
                    auto *sub = new QMenu(count > 0 ? QStringLiteral("%1 (%2)").arg(info.group).arg(count) : info.group, menu);
                    sub->setEnabled(on);
                    menu->addMenu(sub);
                    groups.insert(info.group, sub);
                }
            }
            for (const KFileItemModel::RoleInfo &info : infos) {
                if (info.role == "text") {
                    continue;
                }
                QMenu *target = info.group.isEmpty() ? menu : groups.value(info.group);
                QAction *action = new QAction(info.translation, target);
                if (target == menu) {
                    menu->insertAction(groupsAt, action);
                } else {
                    target->addAction(action);
                }
                action->setCheckable(true);
                action->setChecked(visible.contains(info.role));
                action->setEnabled(on);
                const QByteArray role = info.role;
                connect(action, &QAction::toggled, this, [this, role](bool checked) {
                    QList<QByteArray> roles = m_view->visibleRoles();
                    if (checked && !roles.contains(role)) {
                        roles.append(role);
                    } else if (!checked) {
                        roles.removeAll(role);
                    }
                    m_view->setVisibleRoles(roles);
                });
            }
            columns->setMenu(menu);
            menuButton(columns);
            columns->setToolTip(ngTr("Attributes in columns after the name: dates, size, owner, permissions, tags…", "Attributi in colonne dopo il nome: date, dimensione, proprietario, permessi, tag…"));
            m_flow->addWidget(columns);
        }
        m_flow->invalidate();
    }

public:
    // the height of the row of fields above (the location bar): the bar's buttons and the sort pill take it, so that
    // the two rows are made of the same kind of thing
    void setRowHeight(int height)
    {
        if (height != m_rowHeight) {
            m_rowHeight = height;
            rebuild();
        }
    }

private:
    void applyRowHeight()
    {
        watchOnIcons(); // (buttons made by the last rebuild)
        if (m_rowHeight <= 20 && window()) {
            m_rowHeight = window()->property("_ng_row_height").toInt(); // (the window says it, made before this bar)
        }
        if (m_rowHeight <= 20) {
            return;
        }
        const auto buttons = findChildren<QToolButton *>();
        for (QToolButton *button : buttons) {
            if (button->property("ngPill").toBool()) {
                button->setFixedHeight(m_rowHeight);
            }
        }
        // (the buttons on the right as tall as the row, centred in it: with only the menu left, in the narrowest
        // window, the box shrank to the menu's own height at the top of the row and the menu sat higher than the rest)
        if (m_trailing) {
            m_trailing->setMinimumHeight(m_rowHeight);
            m_trailing->layout()->setAlignment(Qt::AlignVCenter);
            for (int i = 0; i < m_trailing->layout()->count(); ++i) {
                m_trailing->layout()->itemAt(i)->setAlignment(Qt::AlignVCenter);
            }
            m_trailing->layout()->invalidate();
        }
        if (m_sortPill) {
            m_sortPill->setFixedHeight(m_rowHeight);
            const auto segments = m_sortPill->findChildren<QToolButton *>();
            for (QToolButton *segment : segments) {
                segment->setFixedHeight(m_rowHeight - 6); // (2 px of the pill above and below it, inside its border)
            }
        }
    }

    // Count the items of each kind. Only while no filter is active: a filtered view no longer lists the rest.
    void count()
    {
        if (m_active != All || !m_view) {
            return;
        }
        const KFileItemList items = m_view->items();
        for (int i = 0; i < NgKind::CategoryCount; ++i) {
            m_counts[i] = 0;
        }
        m_total = items.count();
        if (m_total <= 4000) { // asking thousands of files for their type would stall the window
            for (const KFileItem &item : items) {
                const QString mimeType = m_view->ngDisplayMime(item);
                const NgKind::Category category = ngKindFor(item.text(), item.isDir(), mimeType).category;
                ++m_counts[category];
            }
        }
        rebuild();
    }

    void setActive(int what)
    {
        m_active = what;
        const int every = (1 << NgKind::CategoryCount) - 1;
        // (by kind, as they were counted: the types met while counting also belong to files of another kind, a .conf
        // is "text/plain" as a .txt is, and leave out a new file of a type not met yet)
        m_view->ngSetKindFilter(what == All ? 0 : what == FilesOnly ? every & ~(1 << NgKind::Folder) : 1 << what);
        rebuild();
    }

    DolphinView *m_view;
    QWidget *m_leading;
    QWidget *m_trailing = nullptr;
    bool m_trailingOverflow = false; // the buttons on the right hidden but the menu (narrowest)
    int m_trailingHiddenWidth = 0;
    QHBoxLayout *m_leadingLayout = nullptr;
    NgFlowLayout *m_flow;
    QPointer<QWidget> m_sortPill, m_sortCaption, m_sortCompact; // the sorting as a pill, or as one button when narrow
    int m_rowHeight = 0; // the height of the row of fields above, which the buttons take (0: their own)
    bool m_fitting = false; // fitSorting() is running
    bool m_fitPending = false; // fitSorting() is scheduled
    bool m_trailingIconsOnly = false; // the named buttons on the right show only their icon (see fitSorting)
    int m_trailingTextWidth = 0; // the width their names take
    QPointer<QToolButton> m_groups; // the groups button (icon only when even the compact bar is too wide)
    QColor m_onText; // the colour of text on the fill of a button that is on, as the style sheet has it (and so its icon)
    QPointer<QToolButton> m_filters, m_cards; // the filters and cards buttons (icon only when narrower still)
    QToolButton *m_paste = nullptr; // "paste here", on the right: shown while files wait in the clipboard
    QToolButton *m_ownView = nullptr; // "this folder's view", on the right: shown when the folder has one of its own
    QList<QPointer<QWidget>> m_gaps; // the spaces between the groups of the bar (narrower when the bar is)
    DolphinView::Mode m_modeBeforeCards = DolphinView::DetailsView; // the cards button goes back to this
    QPointer<QLineEdit> m_filter; // (null once the tool bar that held it was built anew: made again, see makeFilter)
    QPointer<QHBoxLayout> m_row;
    int m_active = All;
    int m_total = 0;
    int m_counts[NgKind::CategoryCount] = {};
};

// dolphin-ng: reads a picture away from the window's thread, which a photo of a camera stops for a good part of a second.
// At most \a longest pixels a side. \a done is called in the window's thread, with the picture (null: not readable) and
// its own size, unless \a context is gone by then
static void ngReadPicture(const QString &path, int longest, QObject *context, const std::function<void(const QImage &, const QSize &)> &done)
{
    QThreadPool::globalInstance()->start([path, longest, guard = QPointer<QObject>(context), done] {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        QSize size = reader.size();
        if (size.isValid() && qMax(size.width(), size.height()) > longest) {
            reader.setScaledSize(size.scaled(longest, longest, Qt::KeepAspectRatio));
        }
        if (reader.transformation() & QImageIOHandler::TransformationRotate90) {
            size.transpose();
        }
        const QImage image = reader.read();
        if (!size.isValid()) {
            size = image.size();
        }
        QMetaObject::invokeMethod(
            qApp,
            [guard, done, image, size] {
                if (guard) {
                    done(image, size);
                }
            },
            Qt::QueuedConnection);
    });
}

// dolphin-ng: a picture that fits its area, zooms with the mouse wheel around the pointer and pans by dragging
class NgZoomImage : public QWidget
{
public:
    explicit NgZoomImage(QWidget *parent)
        : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        setMinimumSize(200, 120);
    }

    void setPixmap(const QPixmap &pixmap, bool keepView = false)
    {
        stopMovie();
        m_pixmap = pixmap;
        if (!keepView) {
            applyWantedZoom();
        }
        update();
    }

    // a picture that is not the content (the type icon of a file without a preview): never zoomed
    void setPlainPixmap(const QPixmap &pixmap)
    {
        stopMovie();
        m_pixmap = pixmap;
        m_zoom = 1.0;
        m_offset = QPointF();
        update();
    }

    // The zoom chosen on the last item is kept for the next ones (in this session, in every window): who enlarges
    // one PDF to read it wants the next one enlarged too. A page taller than wide starts from its top.
    void applyWantedZoom()
    {
        m_zoom = s_wantedZoom;
        m_offset = QPointF();
        if (m_zoom > 1.0 && !m_pixmap.isNull() && m_pixmap.height() > m_pixmap.width() * 1.15) {
            m_offset = QPointF(0, 1e6);
        }
        clampOffset();
    }

    // an animated picture (GIF, APNG, WebP): plays in a loop, zoom and pan work on the running frames
    void setMovie(const QString &path)
    {
        stopMovie();
        m_movie = new QMovie(path, QByteArray(), this);
        // (no frame kept: all of a long one, at 8 MB each in full HD, took gigabytes)
        connect(m_movie, &QMovie::frameChanged, this, [this] {
            m_pixmap = m_movie->currentPixmap();
            update();
        });
        m_movie->start();
        m_pixmap = m_movie->currentPixmap();
        applyWantedZoom();
    }

    void stopMovie()
    {
        if (m_movie) {
            m_movie->stop();
            delete m_movie;
            m_movie = nullptr;
        }
    }

    void zoomBy(qreal factor)
    {
        m_zoom = qBound(1.0, m_zoom * factor, 12.0);
        s_wantedZoom = m_zoom;
        clampOffset();
        update();
    }

    void resetZoom()
    {
        m_zoom = 1.0;
        s_wantedZoom = 1.0;
        m_offset = QPointF();
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        if (m_pixmap.isNull()) {
            return;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(target(), m_pixmap, QRectF(m_pixmap.rect()));
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (m_pixmap.isNull()) {
            return;
        }
        const qreal oldZoom = m_zoom;
        m_zoom = qBound(1.0, m_zoom * std::pow(1.2, event->angleDelta().y() / 120.0), 12.0);
        s_wantedZoom = m_zoom;
        // keep the point under the pointer where it is
        const QPointF fromCentre = event->position() - QPointF(width(), height()) / 2.0;
        m_offset = fromCentre - (fromCentre - m_offset) * (m_zoom / oldZoom);
        clampOffset();
        update();
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        m_dragFrom = event->position();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() & Qt::LeftButton) {
            m_offset += event->position() - m_dragFrom;
            m_dragFrom = event->position();
            clampOffset();
            update();
        }
    }

private:
    QSizeF fitted() const
    {
        return QSizeF(m_pixmap.size()).scaled(QSizeF(size()), Qt::KeepAspectRatio) * m_zoom;
    }
    QRectF target() const
    {
        const QSizeF s = fitted();
        return QRectF(QPointF((width() - s.width()) / 2.0, (height() - s.height()) / 2.0) + m_offset, s);
    }
    void clampOffset()
    {
        const QSizeF s = fitted();
        const qreal maxX = qMax(0.0, (s.width() - width()) / 2.0);
        const qreal maxY = qMax(0.0, (s.height() - height()) / 2.0);
        m_offset = QPointF(qBound(-maxX, m_offset.x(), maxX), qBound(-maxY, m_offset.y(), maxY));
    }

    QPixmap m_pixmap;
    QMovie *m_movie = nullptr;
    qreal m_zoom = 1.0;
    static inline qreal s_wantedZoom = 1.0; // see applyWantedZoom()
    QPointF m_offset;
    QPointF m_dragFrom;
};

// dolphin-ng: a card with a preview of one item and its main actions, shown over the list right under the item's row.
// Text files show their first lines, folders their first entries, everything else the thumbnail KIO can make.
class NgPreviewCard : public QWidget
{
public:
    NgPreviewCard(DolphinView *view, QWidget *parent)
        : QWidget(parent)
        , m_view(view)
    {
        setMouseTracking(true); // edge cursors
        applyStyle();
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 10);
        layout->setSpacing(8);

        // ---- the picture area, with its overlays (type chip top-left, zoom top-right, video bar at the bottom)
        m_art = new QWidget(this);
        m_art->setObjectName(QStringLiteral("art"));
        m_art->setAutoFillBackground(true);
        m_art->setMinimumHeight(90);
        m_art->setMouseTracking(true);
        m_art->installEventFilter(this);
        auto *artLayout = new QVBoxLayout(m_art);
        artLayout->setContentsMargins(0, 0, 0, 0);
        m_stack = new QStackedLayout();
        artLayout->addLayout(m_stack);
        m_preview = new QLabel(m_art);
        m_preview->setObjectName(QStringLiteral("textPreview"));
        m_preview->setTextFormat(Qt::PlainText);
        m_preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        m_preview->setMargin(10);
        m_image = new NgZoomImage(m_art);
        m_stack->addWidget(m_preview);
        m_stack->addWidget(m_image);
        layout->addWidget(m_art, 1);

        m_chip = new QLabel(m_art);
        m_chip->setObjectName(QStringLiteral("chip"));
        m_zoomBar = new QWidget(m_art);
        auto *zoomLayout = new QHBoxLayout(m_zoomBar);
        zoomLayout->setContentsMargins(0, 0, 0, 0);
        zoomLayout->setSpacing(4);
        auto overlayButton = [this, zoomLayout](const QString &text, const QString &tip, std::function<void()> action) {
            auto *button = new QToolButton(m_zoomBar);
            button->setObjectName(QStringLiteral("overlay"));
            button->setText(text);
            button->setToolTip(tip);
            button->setAutoRaise(true);
            connect(button, &QToolButton::clicked, this, action);
            zoomLayout->addWidget(button);
            return button;
        };
        overlayButton(QStringLiteral("−"), ngTr("Zoom out", "Riduci"), [this] {
            m_image->zoomBy(1 / 1.25);
        });
        overlayButton(QStringLiteral("+"), ngTr("Zoom in (also with the mouse wheel)", "Ingrandisci (anche con la rotellina)"), [this] {
            m_image->zoomBy(1.25);
        });
        overlayButton(QStringLiteral("⤢"), ngTr("Fit", "Adatta"), [this] {
            m_image->resetZoom();
        });

        // video: muted while the card is open by hovering, a thin bar on the picture while the mouse is on it
        m_player = new QMediaPlayer(this);
        m_audio = new QAudioOutput(this);
        m_audio->setVolume(0.6);
        m_player->setAudioOutput(m_audio);
        // frames go through a sink into the picture widget (a QVideoWidget is a native window: nothing can be drawn over it)
        m_sink = new QVideoSink(this);
        m_player->setVideoSink(m_sink);
        connect(m_sink, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame &frame) {
            if (m_kind != Video || !frame.isValid()) {
                return;
            }
            m_image->setPixmap(QPixmap::fromImage(frame.toImage()), true);
            if (!m_mediaSize.isValid() && frame.size().isValid()) {
                m_mediaSize = frame.size();
                updateChip();
                place();
            }
        });
        m_player->setLoops(QMediaPlayer::Infinite);
        m_videoBar = new QWidget(m_art);
        m_videoBar->setObjectName(QStringLiteral("videoBar"));
        auto *barLayout = new QHBoxLayout(m_videoBar);
        barLayout->setContentsMargins(6, 3, 6, 3);
        barLayout->setSpacing(6);
        m_playButton = new QToolButton(m_videoBar);
        m_playButton->setObjectName(QStringLiteral("barButton"));
        m_playButton->setAutoRaise(true);
        m_playButton->setIcon(QIcon::fromTheme(QStringLiteral("media-playback-pause")));
        connect(m_playButton, &QToolButton::clicked, this, [this] {
            if (m_player->playbackState() == QMediaPlayer::PlayingState) {
                m_player->pause();
            } else {
                m_player->play();
            }
        });
        m_position = new QSlider(Qt::Horizontal, m_videoBar);
        m_position->setRange(0, 1000);
        connect(m_position, &QSlider::sliderMoved, this, [this](int value) {
            m_player->setPosition(m_player->duration() * value / 1000);
        });
        m_time = new QLabel(m_videoBar);
        m_muteButton = new QToolButton(m_videoBar);
        m_muteButton->setObjectName(QStringLiteral("barButton"));
        m_muteButton->setAutoRaise(true);
        connect(m_muteButton, &QToolButton::clicked, this, [this] {
            m_audio->setMuted(!m_audio->isMuted());
        });
        barLayout->addWidget(m_playButton);
        barLayout->addWidget(m_position, 1);
        barLayout->addWidget(m_time);
        barLayout->addWidget(m_muteButton);
        connect(m_player, &QMediaPlayer::positionChanged, this, [this] {
            updateVideoBar();
        });
        connect(m_player, &QMediaPlayer::durationChanged, this, [this] {
            updateVideoBar();
            updateChip();
        });
        connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this] {
            updateVideoBar();
        });
        connect(m_audio, &QAudioOutput::mutedChanged, this, [this] {
            updateVideoBar();
        });
        connect(m_player, &QMediaPlayer::metaDataChanged, this, [this] {
            updateChip();
        });
        m_videoBar->hide();

        // ---- name, chips, actions
        m_title = new QLabel(this);
        m_title->setObjectName(QStringLiteral("title"));
        layout->addWidget(m_title);
        m_metaRow = new QWidget(this);
        m_metaFlow = new NgFlowLayout(m_metaRow, 6, 6);
        m_metaFlow->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_metaRow);

        // the four actions share one pill, like the sort choices and the actions of a card; "Open" is raised in it
        auto *actionPill = new QWidget(this);
        actionPill->setObjectName(QStringLiteral("actionPill"));
        actionPill->setAttribute(Qt::WA_StyledBackground);
        auto *actions = new QHBoxLayout(actionPill);
        actions->setContentsMargins(3, 3, 3, 3);
        actions->setSpacing(2);
        layout->addWidget(actionPill);
        auto action = [actionPill, this, actions](const QString &text, const QString &icon, bool primary, std::function<void()> run) {
            auto *button = new QPushButton(QIcon::fromTheme(icon), QLatin1Char(' ') + text, actionPill); // the space keeps the icon off the text
            button->setFixedHeight(fontMetrics().height() + 14); // a known height: the rounded ends are half of it
            button->setProperty("kind", primary ? QStringLiteral("primary") : QStringLiteral("plain"));
            button->setCursor(Qt::PointingHandCursor);
            button->setFocusPolicy(Qt::NoFocus);
            connect(button, &QPushButton::clicked, this, [this, run] {
                hide();
                run();
            });
            actions->addWidget(button, 1);
            return button;
        };
        action(ngTr("Open", "Apri"), QStringLiteral("document-open"), true, [this] {
            Q_EMIT m_view->itemActivated(m_item);
        });
        action(ngTr("Open with", "Apri con"), QStringLiteral("system-run"), false, [this] {
            auto *job = new KIO::ApplicationLauncherJob(); // no application given: asks which one
            job->setUrls({m_item.url()});
            job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, window()));
            job->start();
        });
        action(ngTr("Rename", "Rinomina"), QStringLiteral("edit-rename"), false, [this] {
            m_view->renameSelectedItems(); // the controller selected the item before asking for the preview
        });
        action(ngTr("Path", "Percorso"), QStringLiteral("edit-copy"), false, [this] {
            QGuiApplication::clipboard()->setText(m_item.isLocalFile() ? m_item.localPath() : m_item.url().toDisplayString());
        });

        {
            const QString ink = ngIsDark(QApplication::palette()) ? QStringLiteral("255, 255, 255") : QStringLiteral("0, 0, 0");
            const int inner = fontMetrics().height() + 14;
            actionPill->setStyleSheet(QStringLiteral("QWidget#actionPill { background: rgba(%1, 0.05); border: 1px solid rgba(%1, 0.09); border-radius: %2px; }"
                                                     "QPushButton { border: 1px solid transparent; border-radius: %3px; padding: 0 10px; background: transparent; font-weight: 500; }"
                                                     "QPushButton:hover { background: rgba(%1, 0.10); }"
                                                     "QPushButton:pressed { background: rgba(%1, 0.16); }"
                                                     "QPushButton[kind=\"primary\"] { background: rgba(%1, 0.15); border-color: rgba(%1, 0.20); }"
                                                     "QPushButton[kind=\"primary\"]:hover { background: rgba(%1, 0.21); }")
                                          .arg(ink)
                                          .arg((inner + 6) / 2 - 1)
                                          .arg(inner / 2 - 1));
        }

        m_divider = new QWidget(this);
        m_divider->setObjectName(QStringLiteral("divider"));
        m_divider->setFixedHeight(1);
        layout->addWidget(m_divider);
        m_typeRow = new QWidget(this);
        m_typeFlow = new NgFlowLayout(m_typeRow, 6, 6);
        m_typeFlow->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(m_typeRow);

        qApp->installEventFilter(this);
        applyWindowMode();
        connect(NgSettings::instance(), &NgSettings::changed, this, [this] {
            applyWindowMode();
        });
        hide();
    }

    // PREVIEW_FLOAT=1: the card is a frameless window of its own above Dolphin's window, free to open over the
    // side panel or past the window's edge; otherwise it is a child of the view and stays inside it.
    void applyWindowMode()
    {
        const bool floating = ngSetting("PREVIEW_FLOAT") == QLatin1String("1");
        if (floating == isWindow()) {
            return;
        }
        hide();
        if (floating) {
            // a window that never takes the focus: the keyboard stays on the list, the window manager leaves Dolphin active
            setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus);
            setAttribute(Qt::WA_TranslucentBackground, true);
            setAttribute(Qt::WA_ShowWithoutActivating, true);
        } else {
            setWindowFlags(Qt::Widget);
            setAttribute(Qt::WA_TranslucentBackground, false);
            setAttribute(Qt::WA_ShowWithoutActivating, false);
        }
    }

    // where the card may go: the screen (floating) or the view it belongs to, in the card's own coordinates
    QRect hostArea() const
    {
        if (isWindow()) {
            const QScreen *screen = QGuiApplication::screenAt(m_rowRect.center());
            return (screen ? screen : parentWidget()->screen())->availableGeometry();
        }
        return QRect(QPoint(0, 0), parentWidget()->size());
    }

    QPoint toHost(const QPoint &globalPos) const
    {
        return isWindow() ? globalPos : parentWidget()->mapFromGlobal(globalPos);
    }

    // is the pointer on the card? (a window of its own may not have had its enter event yet: ask the pointer)
    bool pointerOnCard() const
    {
        return isWindow() ? QRect(pos(), size()).contains(QCursor::pos()) : underMouse();
    }

    // Opened by hovering a row (PREVIEW_HOVER): the card goes away when the mouse leaves both the row and the card.
    void showForHover(const KFileItem &item, const QRect &rowRect)
    {
        if (isVisible() && item.url() == m_item.url()) {
            return;
        }
        m_hiddenAt.invalidate();
        showFor(item, rowRect);
        m_hover = true;
        m_audio->setMuted(mimeOf(m_item).startsWith(QLatin1String("video/"))); // a video opened by passing by stays quiet
        updateVideoBar();
    }

    void hoverEnded()
    {
        if (!m_hover || !isVisible()) {
            return;
        }
        // give the mouse a moment to reach the card
        QTimer::singleShot(260, this, [this] {
            if (m_hover && isVisible() && !pointerOnCard() && !QApplication::activePopupWidget()) {
                hide();
            }
        });
    }

    void showFor(const KFileItem &item, const QRect &rowRect)
    {
        m_hover = false;
        // a second click on the same preview button closes the card (the press already hid it)
        if (m_hiddenAt.isValid() && m_hiddenAt.elapsed() < 400 && item.url() == m_item.url()) {
            m_hiddenAt.invalidate();
            return;
        }
        m_item = item;
        m_rowRect = rowRect;
        m_mediaSize = QSize();
        m_title->setText(m_title->fontMetrics().elidedText(item.text(), Qt::ElideMiddle, 600));
        m_title->setToolTip(item.text());
        rebuildMeta();
        rebuildTypeButtons();
        fillPreview();
        updateChip();
        m_audio->setMuted(false);
        place();
        placeOverlays(); // the stacked layout raised its current widget over the chip and the zoom buttons
        show();
        raise();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event)
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool dark = ngIsDark(palette());
        const QColor window = palette().color(QPalette::Window);
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        // the glass sheet: a little lighter than the window, brighter towards the top, a bright hairline on top
        QLinearGradient sheet(frame.topLeft(), frame.bottomLeft());
        sheet.setColorAt(0.0, dark ? window.lighter(132) : window.darker(102));
        sheet.setColorAt(0.35, dark ? window.lighter(120) : window.darker(104));
        sheet.setColorAt(1.0, dark ? window.lighter(116) : window.darker(105));
        painter.setPen(QPen(dark ? QColor(255, 255, 255, 34) : QColor(0, 0, 0, 40), 1));
        painter.setBrush(sheet);
        painter.drawRoundedRect(frame, 14, 14);
        painter.setPen(QPen(QColor(255, 255, 255, dark ? 70 : 200), 1));
        painter.drawLine(QPointF(frame.left() + 14, frame.top() + 1), QPointF(frame.right() - 14, frame.top() + 1));
        // resize grip: three short diagonal strokes in the bottom-right corner
        QColor grip = palette().color(QPalette::WindowText);
        grip.setAlphaF(0.35);
        painter.setPen(QPen(grip, 1.2));
        const QPointF corner(width() - 5, height() - 5);
        for (int i = 0; i < 3; ++i) {
            const qreal d = 4 + i * 4;
            painter.drawLine(QPointF(corner.x() - d, corner.y()), QPointF(corner.x(), corner.y() - d));
        }
    }

    // ---- resizing by the right / bottom edge or the corner
    Qt::Edges edgesAt(const QPoint &pos) const
    {
        Qt::Edges edges;
        if (pos.x() >= width() - EdgeWidth) {
            edges |= Qt::RightEdge;
        }
        if (pos.y() >= height() - EdgeWidth) {
            edges |= Qt::BottomEdge;
        }
        if (QRect(width() - 18, height() - 18, 18, 18).contains(pos)) {
            edges = Qt::RightEdge | Qt::BottomEdge;
        }
        return edges;
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        m_resizing = event->button() == Qt::LeftButton ? edgesAt(event->pos()) : Qt::Edges();
        if (m_resizing) {
            m_resizeStart = event->globalPosition().toPoint();
            m_resizeSize = size();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_resizing) {
            const QPoint delta = event->globalPosition().toPoint() - m_resizeStart;
            QSize next = m_resizeSize;
            if (m_resizing & Qt::RightEdge) {
                next.setWidth(m_resizeSize.width() + delta.x());
            }
            if (m_resizing & Qt::BottomEdge) {
                next.setHeight(m_resizeSize.height() + delta.y());
            }
            const QRect area = hostArea();
            next.setWidth(qBound(MinimumWidth, next.width(), qMax(MinimumWidth, area.right() - x() - 4)));
            next.setHeight(qBound(MinimumHeight, next.height(), qMax(MinimumHeight, area.bottom() - y() - 4)));
            resize(next);
            return;
        }
        const Qt::Edges edges = edgesAt(event->pos());
        setCursor(edges == (Qt::RightEdge | Qt::BottomEdge) ? Qt::SizeFDiagCursor
                      : edges & Qt::RightEdge               ? Qt::SizeHorCursor
                      : edges & Qt::BottomEdge              ? Qt::SizeVerCursor
                                                            : Qt::ArrowCursor);
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (m_resizing) {
            m_resizing = Qt::Edges();
            // remembered for the next time: the width always, the height only for cards without a picture to fit
            setNgSetting("PREVIEW_SIZE", QStringLiteral("%1x%2").arg(width()).arg(height()));
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        if (m_hover && isVisible()) {
            // left the card: if the mouse is not back on a row, close; a row re-opens it after its delay
            QTimer::singleShot(120, this, [this] {
                if (m_hover && isVisible() && !pointerOnCard() && !QApplication::activePopupWidget()) {
                    hide(); // (a menu of the card holds the mouse: not a leave)
                }
            });
        }
    }

    void hideEvent(QHideEvent *event) override
    {
        m_hiddenAt.start();
        m_player->stop();
        m_player->setSource(QUrl());
        m_image->stopMovie();
        QWidget::hideEvent(event);
    }

    void changeEvent(QEvent *event) override
    {
        QWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange) {
            applyStyle();
        }
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == m_art) {
            if (event->type() == QEvent::Resize) {
                placeOverlays();
            } else if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
                updateVideoBar();
            }
            return false;
        }
        if (isVisible()) {
            if (event->type() == QEvent::MouseButtonPress) {
                const auto *mouse = static_cast<QMouseEvent *>(event);
                if (QApplication::activePopupWidget()) {
                    // a click in a menu of the card (or any popup) is not a click elsewhere
                } else if (!QRect(mapToGlobal(QPoint(0, 0)), size()).contains(mouse->globalPosition().toPoint())) {
                    close(); // a click anywhere else closes the card; the click still does its job
                }
            } else if (event->type() == QEvent::Wheel) {
                const auto *wheel = static_cast<QWheelEvent *>(event);
                if (!QRect(mapToGlobal(QPoint(0, 0)), size()).contains(wheel->globalPosition().toPoint())) {
                    close(); // scrolling the list closes the card; over the card the wheel zooms the picture
                }
            } else if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
                close();
                return true;
            } else if (isWindow() && m_view && watched == m_view->window() && (event->type() == QEvent::Move || event->type() == QEvent::Resize || event->type() == QEvent::Hide)) {
                hide(); // the floating card is tied to the row's place on screen
            } else if (isWindow() && watched == parentWidget() && event->type() == QEvent::Hide) {
                hide(); // (its tab was left or closed with the keyboard)
            } else if (isWindow() && event->type() == QEvent::ApplicationDeactivate) {
                hide(); // another application took over
            }
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    enum Kind { Picture, Animation, Video, Audio, Text, Folder, Other };

    QString mimeOf(const KFileItem &item) const
    {
        const QString mime = m_view ? m_view->ngDisplayMime(item) : QString();
        return !mime.isEmpty() ? mime : (item.isMimeTypeKnown() ? item.mimetype() : QString());
    }

    // dolphin-ng: the type icon is the content type's only when the model stored one that won; otherwise the item
    // keeps its own icon (a desktop file, a folder without a local path)
    QString typeIconName(const KFileItem &item) const
    {
        const QString contentMime = m_view ? m_view->ngDisplayMime(item.url()) : QString();
        const QString kdeMime = item.isMimeTypeKnown() ? item.mimetype() : QString();
        return !contentMime.isEmpty() && contentMime != kdeMime ? ngMimeIconName(contentMime) : item.iconName();
    }

    Kind kindOf(const KFileItem &item) const
    {
        const QString mime = mimeOf(item);
        if (item.isDir()) {
            return Folder;
        }
        if (mime == QLatin1String("image/gif") || mime == QLatin1String("image/apng") || mime == QLatin1String("image/webp")) {
            return Animation;
        }
        if (mime.startsWith(QLatin1String("image/"))) {
            return Picture;
        }
        if (mime.startsWith(QLatin1String("video/"))) {
            return Video;
        }
        if (mime.startsWith(QLatin1String("audio/"))) {
            return Audio;
        }
        const QMimeType mimeType = QMimeDatabase().mimeTypeForName(mime);
        if (mimeType.isValid() && mimeType.inherits(QStringLiteral("text/plain"))) {
            return Text;
        }
        return Other;
    }

    void applyStyle()
    {
        const bool dark = ngIsDark(palette());
        const QString ink = dark ? QStringLiteral("255, 255, 255") : QStringLiteral("0, 0, 0");
        const QString amber = dark ? QStringLiteral("#f1cf9a") : QStringLiteral("#7d4f12");
        const QString amberRgb = dark ? QStringLiteral("217, 163, 90") : QStringLiteral("168, 107, 35");
        setStyleSheet(QStringLiteral(
            "QWidget#art { background: %3; }"
            "QLabel#textPreview { color: %4; background: transparent; }"
            "QLabel#title { font-weight: 700; font-size: 15px; background: transparent; }"
            "QLabel#metaChip { color: rgba(%1, 0.80); padding: 3px 8px; border-radius: 10px; background: rgba(%1, 0.07); border: 1px solid rgba(%1, 0.09); font-size: 12px; }"
            "QLabel#chip { color: white; background: rgba(0, 0, 0, 0.50); border: 1px solid rgba(255, 255, 255, 0.22); border-radius: 10px; padding: 2px 8px; font-size: 11px; font-weight: 600; letter-spacing: 1px; }"
            "QToolButton#overlay { color: white; background: rgba(0, 0, 0, 0.50); border: 1px solid rgba(255, 255, 255, 0.22); border-radius: 8px; min-width: 24px; min-height: 24px; padding: 0; font-size: 14px; font-weight: 600; }"
            "QToolButton#overlay:hover { background: rgba(0, 0, 0, 0.72); }"
            "QWidget#videoBar { background: rgba(0, 0, 0, 0.55); border: 1px solid rgba(255, 255, 255, 0.20); border-radius: 10px; }"
            "QWidget#videoBar QLabel { color: white; font-size: 11px; background: transparent; border: 0; }"
            "QToolButton#barButton { border: 0; background: transparent; padding: 2px; }"
            "QToolButton#barButton:hover { background: rgba(255, 255, 255, 0.18); border-radius: 6px; }"
            "QWidget#videoBar QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: rgba(255, 255, 255, 0.25); }"
            "QWidget#videoBar QSlider::sub-page:horizontal { border-radius: 2px; background: %5; }"
            "QWidget#videoBar QSlider::handle:horizontal { width: 10px; margin: -3px 0; border-radius: 5px; background: white; }"
            "QWidget#divider { background: rgba(%1, 0.10); }"
            "QPushButton { border: 1px solid rgba(%1, 0.12); border-radius: 10px; padding: 7px 8px; background: rgba(%1, 0.07); color: palette(window-text); font-weight: 500; }"
            "QPushButton:hover { background: rgba(%1, 0.13); border-color: rgba(%1, 0.22); }"
            "QPushButton:pressed { background: rgba(%1, 0.18); }"
            "QPushButton[kind=\"primary\"] { background: qlineargradient(x1: 0, y1: 0, x2: 0, y2: 1, stop: 0 rgba(%1, 0.20), stop: 1 rgba(%1, 0.09)); border-color: rgba(%1, 0.28); }"
            "QPushButton[kind=\"primary\"]:hover { background: qlineargradient(x1: 0, y1: 0, x2: 0, y2: 1, stop: 0 rgba(%1, 0.27), stop: 1 rgba(%1, 0.14)); }"
            "QPushButton[kind=\"type\"] { border-radius: 14px; padding: 5px 12px; color: %2; border: 1px solid rgba(%6, 0.45); background: rgba(%6, 0.09); font-weight: 500; }"
            "QPushButton[kind=\"type\"]:hover { background: rgba(%6, 0.20); border-color: rgba(%6, 0.70); }"
            "QPushButton::menu-indicator { image: none; width: 0; }")
                          .arg(ink, amber, dark ? QStringLiteral("#0f1115") : QStringLiteral("#e9e8e3"), dark ? QStringLiteral("rgba(255, 255, 255, 0.86)") : QStringLiteral("rgba(0, 0, 0, 0.82)"), amber, amberRgb));
    }

    void placeOverlays()
    {
        const int w = m_art->width();
        const int h = m_art->height();
        QPainterPath mask;
        mask.addRoundedRect(QRectF(0, 0, w, h), 10, 10);
        m_art->setMask(QRegion(mask.toFillPolygon().toPolygon()));
        m_chip->adjustSize();
        m_chip->move(10, 10);
        m_zoomBar->adjustSize();
        m_zoomBar->move(w - m_zoomBar->width() - 10, 10);
        m_videoBar->setGeometry(10, h - 10 - 32, w - 20, 32);
        m_chip->raise();
        m_zoomBar->raise();
        m_videoBar->raise();
    }

    void updateVideoBar()
    {
        const bool media = m_kind == Video || m_kind == Audio;
        m_videoBar->setVisible(media && (m_art->underMouse() || m_kind == Audio || m_player->playbackState() != QMediaPlayer::PlayingState));
        if (!media) {
            return;
        }
        m_playButton->setIcon(QIcon::fromTheme(m_player->playbackState() == QMediaPlayer::PlayingState ? QStringLiteral("media-playback-pause") : QStringLiteral("media-playback-start")));
        m_muteButton->setIcon(QIcon::fromTheme(m_audio->isMuted() ? QStringLiteral("audio-volume-muted") : QStringLiteral("audio-volume-high")));
        const qint64 duration = m_player->duration();
        if (duration > 0 && !m_position->isSliderDown()) {
            m_position->setValue(int(m_player->position() * 1000 / duration));
        }
        m_time->setText(QStringLiteral("%1 / %2").arg(clock(m_player->position()), clock(duration)));
    }

    static QString clock(qint64 ms)
    {
        const qint64 seconds = ms / 1000;
        if (seconds >= 3600) {
            return QStringLiteral("%1:%2:%3").arg(seconds / 3600).arg((seconds / 60) % 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
        }
        return QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
    }

    // the small label on the picture: type, and the size of a picture or the length of a video
    void updateChip()
    {
        QStringList parts;
        const QString suffix = QFileInfo(m_item.name()).suffix().toUpper();
        parts << (m_item.isDir() ? QStringLiteral("DIR") : suffix.isEmpty() ? QStringLiteral("FILE") : suffix);
        if (m_mediaSize.isValid()) {
            parts << QStringLiteral("%1×%2").arg(m_mediaSize.width()).arg(m_mediaSize.height());
        }
        if ((m_kind == Video || m_kind == Audio) && m_player->duration() > 0) {
            const QSize resolution = m_player->metaData().value(QMediaMetaData::Resolution).toSize();
            if (resolution.isValid() && !m_mediaSize.isValid()) {
                parts << QStringLiteral("%1p").arg(resolution.height());
            }
            parts << clock(m_player->duration());
        }
        m_chip->setText(parts.join(QStringLiteral("  ·  ")));
        m_chip->adjustSize();
    }

    void rebuildMeta()
    {
        while (QLayoutItem *item = m_metaFlow->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        auto chip = [this](const QString &text) {
            auto *label = new QLabel(text, m_metaRow);
            label->setObjectName(QStringLiteral("metaChip"));
            m_metaFlow->addWidget(label);
        };
        const QString mime = mimeOf(m_item);
        chip(mime.isEmpty() ? m_item.mimeComment() : ngMimeComment(mime));
        if (!m_item.isDir()) {
            chip(KIO::convertSize(m_item.size()));
        }
        const QDateTime modified = m_item.time(KFileItem::ModificationTime);
        if (modified.isValid()) {
            chip(ngTr("Modified %1 · %2", "Modificato %1 · %2").arg(QLocale().toString(modified.date(), QLocale::ShortFormat), ngAgoText(modified)));
        }
    }

    // Runs a command line tool in the folder of the item, as the quick actions of the rows do: nothing that is there is
    // written over, and the jobs' list says how it went. The folder view picks the result up by itself.
    void run(const QString &program, const QStringList &arguments)
    {
        if (QStandardPaths::findExecutable(program).isEmpty()) {
            KMessageBox::error(window(), ngTr("This needs the program “%1”, which is not installed.", "Serve il programma «%1», che non è installato.").arg(program));
            return;
        }
        const QString folder = m_item.url().adjusted(QUrl::RemoveFilename).toLocalFile();
        if (!NgActivity::self()->start(m_item.url(), m_actionName, program, arguments, folder)) {
            KMessageBox::error(window(), ngTr("“%1” could not be started.", "Impossibile avviare «%1».").arg(program));
        }
    }

    QPushButton *addTypeButton(const QString &text, std::function<void()> action, bool keepOpen = false)
    {
        auto *button = new QPushButton(text, m_typeRow);
        button->setProperty("kind", QStringLiteral("type"));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QPushButton::clicked, this, [this, action, keepOpen, text] {
            m_actionName = text;
            if (!keepOpen) {
                hide();
            }
            action();
        });
        m_typeFlow->addWidget(button);
        return button;
    }

    // a pill that opens a menu of choices; `choices` are (label, arguments for `program`) pairs
    void addTypeMenu(const QString &text, const QString &program, const QList<std::pair<QString, QStringList>> &choices)
    {
        QPushButton *button = addTypeButton(text, [] {}, true);
        auto *menu = new QMenu(button);
        for (const auto &[label, arguments] : choices) {
            menu->addAction(label, this, [this, program, arguments, name = text.chopped(1) + QLatin1Char(' ') + label] {
                m_actionName = name; // ("Resize 50 %")
                hide();
                run(program, arguments);
            });
        }
        button->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] {
            // menu closed without a choice while the card was opened by hovering: close it unless the mouse is back on it
            QTimer::singleShot(300, this, [this] {
                if (m_hover && isVisible() && !pointerOnCard() && !QApplication::activePopupWidget()) {
                    hide();
                }
            });
        });
    }

    // The pills that make sense for this kind of file (images, archives, PDF, audio, video).
    void rebuildTypeButtons()
    {
        while (QLayoutItem *item = m_typeFlow->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        const bool any = m_item.isLocalFile() && !m_item.isDir();
        if (!any) {
            m_divider->hide();
            m_typeRow->hide();
            return;
        }
        const QString path = m_item.localPath();
        const QFileInfo info(path);
        const QString base = info.completeBaseName();
        const QString suffix = info.suffix();
        const QString mime = mimeOf(m_item);
        const QString kdeMime = m_item.isMimeTypeKnown() ? m_item.mimetype() : QString();
        const bool isImage = mime.startsWith(QLatin1String("image/")) && !mime.contains(QLatin1String("svg"));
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
        // dolphin-ng: extraction is an archive operation, so it follows the KDE type (not a display content type)
        if (archives.contains(kdeMime)) {
            addTypeButton(ngTr("Extract here into a subfolder", "Estrai qui in sottocartella"), [this, path] {
                if (!QStandardPaths::findExecutable(QStringLiteral("ark")).isEmpty()) {
                    run(QStringLiteral("ark"), {QStringLiteral("--batch"), QStringLiteral("--autosubfolder"), path});
                } else {
                    run(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), path, QStringLiteral("-C"), QFileInfo(path).completeBaseName()});
                }
            });
        }
        if (isImage) {
            addTypeMenu(ngTr("Resize…", "Ridimensiona…"),
                        QStringLiteral("magick"),
                        {{QStringLiteral("75 %"), {path, QStringLiteral("-resize"), QStringLiteral("75%"), QStringLiteral("%1-75.%2").arg(base, suffix)}},
                         {QStringLiteral("50 %"), {path, QStringLiteral("-resize"), QStringLiteral("50%"), QStringLiteral("%1-50.%2").arg(base, suffix)}},
                         {QStringLiteral("25 %"), {path, QStringLiteral("-resize"), QStringLiteral("25%"), QStringLiteral("%1-25.%2").arg(base, suffix)}},
                         {ngTr("Width 1920", "Larghezza 1920"), {path, QStringLiteral("-resize"), QStringLiteral("1920x>"), QStringLiteral("%1-1920.%2").arg(base, suffix)}},
                         {ngTr("Width 1280", "Larghezza 1280"), {path, QStringLiteral("-resize"), QStringLiteral("1280x>"), QStringLiteral("%1-1280.%2").arg(base, suffix)}},
                         {ngTr("Width 800", "Larghezza 800"), {path, QStringLiteral("-resize"), QStringLiteral("800x>"), QStringLiteral("%1-800.%2").arg(base, suffix)}}});
            QList<std::pair<QString, QStringList>> formats;
            for (const char *format : {"png", "jpg", "webp", "avif", "tiff", "bmp"}) {
                if (QString::fromLatin1(format) != suffix.toLower() && !(suffix.toLower() == QLatin1String("jpeg") && QLatin1String(format) == QLatin1String("jpg"))) {
                    formats.append({QString::fromLatin1(format).toUpper(), {path, QStringLiteral("%1.%2").arg(base, QString::fromLatin1(format))}});
                }
            }
            addTypeMenu(ngTr("Convert to…", "Converti in…"), QStringLiteral("magick"), formats);
            if (mime == QLatin1String("image/gif")) {
                addTypeButton(ngTr("To MP4", "In MP4"), [this, path, base] {
                    run(QStringLiteral("ffmpeg"), {QStringLiteral("-i"), path, QStringLiteral("-movflags"), QStringLiteral("faststart"), QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), QStringLiteral("-vf"), QStringLiteral("scale=trunc(iw/2)*2:trunc(ih/2)*2"), QStringLiteral("%1.mp4").arg(base)});
                });
            }
        } else if (mime == QLatin1String("application/pdf")) {
            addTypeButton(ngTr("Extract the text", "Estrai il testo"), [this, path, base] {
                run(QStringLiteral("pdftotext"), {QStringLiteral("-layout"), path, QStringLiteral("%1.txt").arg(base)});
            });
            addTypeButton(ngTr("Pages to PNG", "Pagine in PNG"), [this, path, base] {
                run(QStringLiteral("pdftoppm"), {QStringLiteral("-png"), QStringLiteral("-r"), QStringLiteral("150"), path, base});
            });
        } else if (mime.startsWith(QLatin1String("audio/"))) {
            if (suffix.toLower() != QLatin1String("mp3")) {
                addTypeButton(ngTr("To MP3", "In MP3"), [this, path, base] {
                    run(QStringLiteral("ffmpeg"), {QStringLiteral("-i"), path, QStringLiteral("-q:a"), QStringLiteral("2"), QStringLiteral("%1.mp3").arg(base)});
                });
            }
            addTypeButton(ngTr("To FLAC", "In FLAC"), [this, path, base] {
                run(QStringLiteral("ffmpeg"), {QStringLiteral("-i"), path, QStringLiteral("%1.flac").arg(base)});
            });
        } else if (mime.startsWith(QLatin1String("video/"))) {
            addTypeButton(ngTr("To MP4 (H.264)", "In MP4 (H.264)"), [this, path, base] {
                run(QStringLiteral("ffmpeg"), {QStringLiteral("-i"), path, QStringLiteral("-c:v"), QStringLiteral("libx264"), QStringLiteral("-crf"), QStringLiteral("23"), QStringLiteral("-c:a"), QStringLiteral("aac"), QStringLiteral("%1.mp4").arg(base)});
            });
            addTypeButton(ngTr("Extract the audio (MP3)", "Estrai l'audio (MP3)"), [this, path, base] {
                run(QStringLiteral("ffmpeg"), {QStringLiteral("-i"), path, QStringLiteral("-vn"), QStringLiteral("-q:a"), QStringLiteral("2"), QStringLiteral("%1.mp3").arg(base)});
            });
            addTypeButton(ngTr("Frame to PNG", "Fotogramma in PNG"), [this, path, base] {
                const qint64 at = m_player->position() / 1000;
                run(QStringLiteral("ffmpeg"), {QStringLiteral("-ss"), QString::number(at), QStringLiteral("-i"), path, QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("%1-%2s.png").arg(base).arg(at)});
            }, true);
        }
        const bool some = m_typeFlow->count() > 0;
        m_divider->hide(); // no rule between the two rows of actions
        m_typeRow->setVisible(some);
    }

    // The card takes the shape of what it shows: a picture or video sets the height of its area from its
    // proportions (a landscape picture gets a wider card, a portrait one a taller card); text and folders get a
    // short block of lines; audio only the bar. A width the user dragged it to is kept (PREVIEW_SIZE).
    void place()
    {
        const QRect area = hostArea();
        int width = 440;
        int height = 0; // 0: from the content
        const QStringList saved = ngSetting("PREVIEW_SIZE").split(QLatin1Char('x'));
        const bool userSize = saved.size() == 2 && saved.at(0).toInt() >= MinimumWidth && saved.at(1).toInt() >= MinimumHeight;
        if (userSize) {
            width = saved.at(0).toInt();
        }
        qreal aspect = 0; // width / height of the picture, when known
        if (m_mediaSize.isValid() && m_mediaSize.height() > 0) {
            aspect = qreal(m_mediaSize.width()) / m_mediaSize.height();
            if (!userSize) {
                width = aspect > 1.3 ? 520 : aspect < 0.8 ? 380 : 440;
            }
        } else if (m_kind == Video) {
            aspect = 16.0 / 9.0;
            if (!userSize) {
                width = 520;
            }
        }
        width = qMin(width, qMax(MinimumWidth, area.width() - 8));
        const int artWidth = width - 16;
        int artHeight;
        switch (m_kind) {
        case Picture:
        case Animation:
        case Video:
            artHeight = aspect > 0 ? qRound(artWidth / aspect) : qRound(artWidth * 0.66);
            artHeight = qBound(140, artHeight, qRound(artWidth * 1.4));
            break;
        case Audio:
            artHeight = 52;
            break;
        case Text:
        case Folder:
            artHeight = 170;
            break;
        default:
            artHeight = 150;
            break;
        }
        if (userSize && m_kind != Picture && m_kind != Animation && m_kind != Video) {
            height = saved.at(1).toInt();
        } else {
            // the rest of the card below the picture
            m_art->setFixedHeight(artHeight);
            height = sizeHint().height();
            m_art->setMinimumHeight(90);
            m_art->setMaximumHeight(QWIDGETSIZE_MAX);
        }
        height = qMin(qMax(height, MinimumHeight), qMax(MinimumHeight, area.height() - 8));

        const QPoint below = toHost(m_rowRect.bottomLeft());
        int y = below.y() + 2;
        if (y + height > area.bottom() - 6) {
            y = toHost(m_rowRect.topLeft()).y() - height - 2; // no room below: open above the row
        }
        // rows: the eye is at the right end of the row, so the card hangs from that end, under the eye
        int x = toHost(m_rowRect.bottomRight()).x() - width - 3;
        if (m_view->viewMode() == DolphinView::CardsView) {
            // cards: the popup opens at the pointer (the eye is in a corner of the card, far from its bottom left),
            // below and to the right of it, or on the other side where there is no room
            const QPoint pointer = toHost(QCursor::pos());
            x = pointer.x() + 14;
            if (x + width > area.right() - 4) {
                x = pointer.x() - 14 - width;
            }
            y = pointer.y() + 14;
            if (y + height > area.bottom() - 6) {
                y = pointer.y() - 14 - height;
            }
        }
        x = qBound(area.left() + 4, x, qMax(area.left() + 4, area.right() - width - 4));
        setGeometry(x, qMax(area.top() + 4, y), width, height);
    }

    void fillPreview()
    {
        // every rebuild is a new generation: a render started for an older type (or item) must not land here
        const int generation = ++m_previewGeneration;
        m_kind = kindOf(m_item);
        m_stack->setCurrentWidget(m_preview);
        m_preview->setPixmap(QPixmap());
        m_preview->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        m_preview->setFont(font());
        m_zoomBar->setVisible(m_kind == Picture || m_kind == Animation);
        m_player->stop();
        m_player->setSource(QUrl());
        const QString path = m_item.localPath();

        if (m_kind == Folder && !path.isEmpty()) {
            // (listed away from the window's thread: a folder of a hundred thousand files takes a second or two)
            m_preview->clear();
            QThreadPool::globalInstance()->start([path, generation, guard = QPointer<NgPreviewCard>(this)] {
                const QStringList entries = QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
                QMetaObject::invokeMethod(
                    qApp,
                    [guard, generation, first = entries.mid(0, 9), more = entries.size() - 9] {
                        if (!guard || generation != guard->m_previewGeneration) {
                            return;
                        }
                        QStringList lines = first;
                        if (more > 0) {
                            lines.append(ngTr("… %1 more", "… altri %1").arg(more));
                        }
                        guard->m_preview->setText(lines.isEmpty() ? ngTr("(empty folder)", "(cartella vuota)") : lines.join(QLatin1Char('\n')));
                    },
                    Qt::QueuedConnection);
            });
            updateVideoBar();
            return;
        }

        if (m_kind == Text && !path.isEmpty()) {
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                QStringList lines = QString::fromUtf8(file.read(8000)).split(QLatin1Char('\n')).mid(0, 9);
                for (QString &line : lines) {
                    line = line.left(140);
                }
                m_preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
                m_preview->setText(lines.join(QLatin1Char('\n')));
                updateVideoBar();
                return;
            }
        }

        if ((m_kind == Video || m_kind == Audio) && !path.isEmpty()) {
            m_stack->setCurrentWidget(m_image);
            const QString iconName = typeIconName(m_item);
            m_image->setPlainPixmap(m_kind == Audio ? QIcon::fromTheme(iconName).pixmap(40, 40) : QPixmap());
            m_player->setSource(QUrl::fromLocalFile(path));
            m_player->play();
            updateVideoBar();
            return;
        }

        // everything else: the type icon at once, then a thumbnail from KIO, then (pictures only) the picture itself,
        // so that zooming in shows real detail
        m_stack->setCurrentWidget(m_image);
        {
            // the icon keeps its size in the middle of the frame: the view fits what it is given to the frame, and
            // a bare 96 px icon came out several times larger and blurred
            QPixmap canvas(640, 420);
            canvas.fill(Qt::transparent);
            QPainter iconPainter(&canvas);
            const QString iconName = typeIconName(m_item);
            QIcon::fromTheme(iconName).paint(&iconPainter, QRect((canvas.width() - 144) / 2, (canvas.height() - 144) / 2, 144, 144));
            iconPainter.end();
            m_image->setPlainPixmap(canvas);
        }
        updateVideoBar();
        const QUrl url = m_item.url();
        if (m_kind == Animation && !path.isEmpty()) {
            QImageReader reader(path);
            m_mediaSize = reader.size();
            m_image->setMovie(path);
            return;
        }
        if (m_kind == Picture && !path.isEmpty()) {
            QImageReader reader(path);
            reader.setAutoTransform(true);
            m_mediaSize = reader.size(); // only the header is read
            if (reader.transformation() & QImageIOHandler::TransformationRotate90) {
                m_mediaSize.transpose();
            }
        }
        KIO::PreviewJob *job = KIO::filePreview(KFileItemList{m_item}, QSize(1024, 640));
        job->setIgnoreMaximumSize(m_item.isLocalFile());
        connect(job, &KIO::PreviewJob::gotPreview, this, [this, url, generation](const KFileItem &, const QPixmap &pixmap) {
            if (isVisible() && m_item.url() == url && generation == m_previewGeneration && !pixmap.isNull() && !m_fullPicture) {
                m_image->setPixmap(pixmap);
            }
        });
        m_fullPicture = false;
        if (!path.isEmpty() && mimeOf(m_item) == QLatin1String("application/pdf")) {
            // a PDF thumbnail is too coarse to zoom into: render the first page properly with pdftoppm (poppler-utils)
            static const QString pdftoppm = QStandardPaths::findExecutable(QStringLiteral("pdftoppm"));
            if (!pdftoppm.isEmpty()) {
                auto *dir = new QTemporaryDir();
                auto *process = new QProcess(this);
                const QString base = dir->filePath(QStringLiteral("page"));
                connect(process, &QProcess::finished, this, [this, url, process, dir, base, generation](int exitCode) {
                    if (exitCode == 0 && isVisible() && m_item.url() == url && generation == m_previewGeneration) {
                        const QPixmap page(base + QStringLiteral(".png"));
                        if (!page.isNull()) {
                            m_fullPicture = true;
                            m_image->setPixmap(page, true);
                        }
                    }
                    process->deleteLater();
                    delete dir;
                });
                process->start(pdftoppm, {QStringLiteral("-png"), QStringLiteral("-r"), QStringLiteral("200"), QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"), QStringLiteral("1"), QStringLiteral("-singlefile"), path, base});
            }
        }
        if (m_kind == Picture && !path.isEmpty() && m_item.size() < 80 * 1024 * 1024) {
            QTimer::singleShot(150, this, [this, url, path, generation] {
                if (!isVisible() || m_item.url() != url || generation != m_previewGeneration) {
                    return;
                }
                // (3200: enough to zoom, without eating memory)
                ngReadPicture(path, 3200, this, [this, url, generation](const QImage &image, const QSize &) {
                    if (!image.isNull() && isVisible() && m_item.url() == url && generation == m_previewGeneration) {
                        m_fullPicture = true;
                        m_image->setPixmap(QPixmap::fromImage(image), true);
                    }
                });
            });
        }
    }

    QPointer<DolphinView> m_view; // (it goes before the card when a tab is closed)
    KFileItem m_item;
    QRect m_rowRect;
    Kind m_kind = Other;
    int m_previewGeneration = 0; // grows with each fillPreview(): older renders are stale
    QSize m_mediaSize;
    QWidget *m_art;
    QLabel *m_preview;
    NgZoomImage *m_image;
    QVideoSink *m_sink;
    QStackedLayout *m_stack;
    QLabel *m_chip;
    QWidget *m_zoomBar;
    QMediaPlayer *m_player;
    QAudioOutput *m_audio;
    QWidget *m_videoBar;
    QToolButton *m_playButton;
    QSlider *m_position;
    QLabel *m_time;
    QToolButton *m_muteButton;
    bool m_fullPicture = false;
    QLabel *m_title;
    QWidget *m_metaRow;
    NgFlowLayout *m_metaFlow;
    QWidget *m_divider;
    QWidget *m_typeRow;
    NgFlowLayout *m_typeFlow;
    QString m_actionName; // of the button pressed last, for the jobs' list
    static constexpr int MinimumWidth = 320;
    static constexpr int MinimumHeight = 260;
    static constexpr int EdgeWidth = 8;
    Qt::Edges m_resizing;
    QPoint m_resizeStart;
    QSize m_resizeSize;
    QElapsedTimer m_hiddenAt;
    bool m_hover = false; // opened by resting the mouse on the row
};

DolphinViewContainer::DolphinViewContainer(const QUrl &url, QWidget *parent)
    : QWidget(parent)
    , m_topLayout(nullptr)
    , m_urlNavigator{new DolphinUrlNavigator(url)}
    , m_urlNavigatorConnected{nullptr}
    , m_searchBar(nullptr)
    , m_searchModeEnabled(false)
    , m_adminBar{nullptr}
    , m_authorizeToEnterFolderAction{nullptr}
    , m_createFolderAction(nullptr)
    , m_messageWidget(nullptr)
    , m_selectionModeTopBar{nullptr}
    , m_view(nullptr)
    , m_filterBar(nullptr)
    , m_selectionModeBottomBar{nullptr}
    , m_statusBar(nullptr)
    , m_statusBarTimer(nullptr)
    , m_statusBarTimestamp()
    , m_grabFocusOnUrlChange{true}
{
    hide();

    m_topLayout = new QGridLayout(this);
    m_topLayout->setSpacing(0);
    m_topLayout->setContentsMargins(0, 0, 0, 0);

    m_messageWidget = new KMessageWidget(this);
    m_messageWidget->setCloseButtonVisible(true);
    m_messageWidget->setPosition(KMessageWidget::Header);
    m_messageWidget->hide();

#if !defined(Q_OS_WIN) && !defined(Q_OS_HAIKU)
    if (getuid() == 0) {
        // We must be logged in as the root user; show a big scary warning
        showMessage(i18n("Running Dolphin as root can be dangerous. Please be careful."), KMessageWidget::Warning);
    }
#endif

    // Initialize filter bar
    m_filterBar = new FilterBar(this);
    m_filterBar->setVisible(GeneralSettings::filterBar(), WithoutAnimation);

    connect(m_filterBar, &FilterBar::filterChanged, this, &DolphinViewContainer::setNameFilter);
    connect(m_filterBar, &FilterBar::filterModeChanged, this, &DolphinViewContainer::setFilterMode);
    connect(m_filterBar, &FilterBar::caseSensitiveChanged, this, &DolphinViewContainer::setFilterCaseSensitive);
    connect(m_filterBar, &FilterBar::closeRequest, this, &DolphinViewContainer::closeFilterBar);
    connect(m_filterBar, &FilterBar::focusViewRequest, this, &DolphinViewContainer::requestFocus);

    // Initialize the main view
    m_view = new DolphinView(url, this);
    connect(m_view, &DolphinView::urlChanged, m_filterBar, &FilterBar::clearIfUnlocked);
    connect(m_view, &DolphinView::urlChanged, m_messageWidget, &KMessageWidget::hide);
    // m_urlNavigator stays in sync with m_view's location changes and
    // keeps track of them so going back and forth in the history works.
    connect(m_view, &DolphinView::urlChanged, m_urlNavigator.get(), &DolphinUrlNavigator::setLocationUrl);
    connect(m_urlNavigator.get(), &DolphinUrlNavigator::urlChanged, this, &DolphinViewContainer::slotUrlNavigatorLocationChanged);
    connect(m_urlNavigator.get(), &DolphinUrlNavigator::urlAboutToBeChanged, this, &DolphinViewContainer::slotUrlNavigatorLocationAboutToBeChanged);
    connect(m_urlNavigator.get(), &DolphinUrlNavigator::urlSelectionRequested, this, &DolphinViewContainer::slotUrlSelectionRequested);
    connect(m_view, &DolphinView::writeStateChanged, this, &DolphinViewContainer::writeStateChanged);
    connect(m_view, &DolphinView::requestItemInfo, this, &DolphinViewContainer::showItemInfo);
    connect(m_view, &DolphinView::itemActivated, this, &DolphinViewContainer::slotItemActivated);
    connect(m_view, &DolphinView::fileMiddleClickActivated, this, &DolphinViewContainer::slotfileMiddleClickActivated);
    connect(m_view, &DolphinView::itemsActivated, this, &DolphinViewContainer::slotItemsActivated);
    connect(m_view, &DolphinView::redirection, this, &DolphinViewContainer::redirect);
    connect(m_view, &DolphinView::directoryLoadingStarted, this, &DolphinViewContainer::slotDirectoryLoadingStarted);
    connect(m_view, &DolphinView::directoryLoadingCompleted, this, &DolphinViewContainer::slotDirectoryLoadingCompleted);
    connect(m_view, &DolphinView::directoryLoadingCanceled, this, &DolphinViewContainer::slotDirectoryLoadingCanceled);
    connect(m_view, &DolphinView::itemCountChanged, this, &DolphinViewContainer::delayedStatusBarUpdate);
    connect(m_view, &DolphinView::selectionChanged, this, &DolphinViewContainer::delayedStatusBarUpdate);
    connect(m_view, &DolphinView::errorMessage, this, &DolphinViewContainer::slotErrorMessageFromView);
    connect(m_view, &DolphinView::urlIsFileError, this, &DolphinViewContainer::slotUrlIsFileError);
    connect(m_view, &DolphinView::activated, this, &DolphinViewContainer::activate);
    connect(m_view, &DolphinView::hiddenFilesShownChanged, this, &DolphinViewContainer::slotHiddenFilesShownChanged);
    connect(m_view, &DolphinView::sortHiddenLastChanged, this, &DolphinViewContainer::slotSortHiddenLastChanged);
    connect(m_view, &DolphinView::currentDirectoryRemoved, this, &DolphinViewContainer::slotCurrentDirectoryRemoved);

    // Initialize status bar
    m_statusBar = new DolphinStatusBar(this);
    m_statusBar->setUrl(m_view->url());
    m_statusBar->setZoomLevel(m_view->zoomLevel());
    connect(m_view, &DolphinView::urlChanged, m_statusBar, &DolphinStatusBar::setUrl);
    connect(m_view, &DolphinView::zoomLevelChanged, m_statusBar, &DolphinStatusBar::setZoomLevel);
    connect(m_view, &DolphinView::infoMessage, m_statusBar, &DolphinStatusBar::setTemporaryRichText);
    connect(m_view, &DolphinView::operationCompletedMessage, m_statusBar, &DolphinStatusBar::setTemporaryRichText);
    connect(m_view, &DolphinView::showTypeAheadFeedback, m_statusBar, &DolphinStatusBar::setTemporaryRichText);
    connect(m_view, &DolphinView::statusBarTextChanged, m_statusBar, &DolphinStatusBar::setDefaultText);
    connect(m_view, &DolphinView::directoryLoadingProgress, m_statusBar, [this](int percent) {
        m_statusBar->showProgress(i18nc("@info:progress", "Loading folder…"), percent);
    });
    connect(m_view, &DolphinView::directorySortingProgress, m_statusBar, [this](int percent) {
        m_statusBar->showProgress(i18nc("@info:progress", "Sorting…"), percent);
    });
    connect(m_statusBar, &DolphinStatusBar::stopPressed, this, &DolphinViewContainer::stopDirectoryLoading);
    connect(m_statusBar, &DolphinStatusBar::zoomLevelChanged, this, &DolphinViewContainer::slotStatusBarZoomLevelChanged);
    connect(m_statusBar, &DolphinStatusBar::showMessage, this, [this](const QString &message, KMessageWidget::MessageType messageType) {
        showMessage(message, messageType);
    });
    connect(m_statusBar, &DolphinStatusBar::widthUpdated, this, &DolphinViewContainer::updateStatusBarGeometry);
    connect(m_statusBar, &DolphinStatusBar::urlChanged, this, &DolphinViewContainer::updateStatusBar);
    connect(this, &DolphinViewContainer::showFilterBarChanged, this, &DolphinViewContainer::updateStatusBar);

    m_statusBarTimer = new QTimer(this);
    m_statusBarTimer->setSingleShot(true);
    m_statusBarTimer->setInterval(300);
    connect(m_statusBarTimer, &QTimer::timeout, this, &DolphinViewContainer::updateStatusBar);

    KIO::FileUndoManager *undoManager = KIO::FileUndoManager::self();
    connect(undoManager, &KIO::FileUndoManager::jobRecordingFinished, this, &DolphinViewContainer::delayedStatusBarUpdate);

    m_topLayout->addWidget(m_messageWidget, positionFor.messageWidget, 0);
    {
        // dolphin-ng: the preview card (the sort/filter bar is the window's, above the tabs: ngCreateSortBar)
        // It is made the first time it is asked for, not with the view: its media player sets up the video
        // decoders of the system when it is created, and that was about a third of the time a window took to open.
        auto holder = std::make_shared<QPointer<NgPreviewCard>>();
        auto card = [this, holder]() -> NgPreviewCard * {
            if (!*holder) {
                *holder = new NgPreviewCard(m_view, this);
            }
            return holder->data();
        };
        connect(m_view, &DolphinView::ngPreviewRequested, this, [this, holder, card](const KFileItem &item, const QRect &rowRect) {
            // in the cards view the eye of a picture opens the lightbox: the picture alone, large
            if (m_view->viewMode() == DolphinView::CardsView && !item.isDir() && item.isLocalFile()
                && m_view->ngDisplayMime(item).startsWith(QLatin1String("image/")) && ngSetting("CARDS_LIGHTBOX").toLower() != QLatin1String("off")) {
                if (*holder) {
                    (*holder)->hide();
                }
                ngOpenLightbox(m_view, item);
                return;
            }
            card()->showFor(item, rowRect);
        });
        connect(m_view, &DolphinView::ngHoverPreviewRequested, this, [card](const KFileItem &item, const QRect &rowRect) {
            card()->showForHover(item, rowRect);
        });
        connect(m_view, &DolphinView::ngHoverPreviewEnded, this, [holder] {
            if (*holder) {
                (*holder)->hoverEnded();
            }
        });
        connect(m_view, &DolphinView::urlChanged, this, [holder] {
            if (*holder) {
                (*holder)->hide();
            }
        });
        auto *quickView = new NgQuickView(m_view, this);
        connect(m_view, &DolphinView::ngQuickViewRequested, quickView, [quickView, holder](const KFileItem &item, const QRect &itemRect) {
            if (!*holder || !(*holder)->isVisible()) {
                quickView->showFor(item, itemRect);
            }
        });
        connect(m_view, &DolphinView::ngQuickViewEnded, quickView, [quickView] {
            quickView->end();
        });
        connect(m_view, &DolphinView::urlChanged, quickView, [quickView] {
            quickView->end();
        });
    }
    m_topLayout->addWidget(m_view, positionFor.view, 0);

    // dolphin-ng: the list of what happened lately has a view of its own (NgRecentView: cards by day, operations that
    // open in place), which stands in for the items while that list is on show. RECENT_LOOK=classic: the item view
    auto showRecent = [this] {
        const QUrl url = m_view->url();
        const bool recent = url.scheme() == QLatin1String("ngrecent") && !url.path().startsWith(QLatin1String("/op/"))
            && ngSetting("RECENT_LOOK").toLower() != QLatin1String("classic");
        auto *recentView = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly);
        if (recent && !recentView) {
            recentView = new NgRecentView(m_view);
            m_view->layout()->addWidget(recentView);
            connect(recentView, &NgRecentView::folderRequested, this, [this](const QUrl &folder) {
                setUrl(folder);
            });
            // (a click in it chooses its half of a split view, as a click among the items does)
            connect(recentView, &NgRecentView::pressed, this, [this] {
                if (!isActive()) {
                    setActive(true);
                }
            });
            connect(recentView, &NgRecentView::listUpdated, m_view, &DolphinView::ngFollowRecent);
        }
        // (the item view goes on listing underneath: the filters, the status bar and the sidebar count on it)
        if (auto *items = m_view->findChild<KItemListContainer *>()) {
            items->setVisible(!recent);
        }
        if (recentView) {
            recentView->setVisible(recent);
            if (recent) {
                recentView->setFilters(m_view->property("_ng_recent_events").toInt(), m_view->property("_ng_recent_kinds").toInt(),
                                       m_view->property("_ng_recent_who").toInt());
                recentView->setUrl(url);
            }
        }
    };
    connect(m_view, &DolphinView::urlChanged, this, showRecent);
    QTimer::singleShot(0, this, showRecent);
    connect(m_view, &DolphinView::activated, this, [this] {
        // (its half of a split view was chosen: the list is looked at again)
        if (m_view->url().scheme() != QLatin1String("ngrecent")) {
            return;
        }
        if (auto *recentView = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly); recentView && recentView->isVisible()) {
            recentView->lookAgain();
        } else {
            m_view->ngLookAgain();
        }
    });
    m_topLayout->addWidget(m_filterBar, positionFor.filterBar, 0);
    if (GeneralSettings::showStatusBar() == GeneralSettings::EnumShowStatusBar::FullWidth) {
        m_topLayout->addWidget(m_statusBar, positionFor.statusBar, 0);
    }
    connect(m_statusBar, &DolphinStatusBar::modeUpdated, this, [this]() {
        const bool statusBarInLayout = m_topLayout->itemAtPosition(positionFor.statusBar, 0);
        if (GeneralSettings::showStatusBar() == GeneralSettings::EnumShowStatusBar::FullWidth) {
            if (!statusBarInLayout) {
                m_topLayout->addWidget(m_statusBar, positionFor.statusBar, 0);
                m_statusBar->setUrl(m_view->url());
            }
        } else {
            if (statusBarInLayout) {
                m_topLayout->removeWidget(m_statusBar);
            }
        }
        updateStatusBarGeometry();
    });
    m_statusBar->setHidden(false);

    setSearchBarVisible(isSearchUrl(url));

    // Update view as the ContentDisplaySettings change
    // this happens here and not in DolphinView as DolphinviewContainer and DolphinView are not in the same build target ATM
    connect(ContentDisplaySettings::self(), &KCoreConfigSkeleton::configChanged, m_view, &DolphinView::reload);

    KFilePlacesModel *placesModel = DolphinPlacesModelSingleton::instance().placesModel();
    connect(placesModel, &KFilePlacesModel::dataChanged, this, &DolphinViewContainer::slotPlacesModelChanged);
    connect(placesModel, &KFilePlacesModel::rowsInserted, this, &DolphinViewContainer::slotPlacesModelChanged);
    connect(placesModel, &KFilePlacesModel::rowsRemoved, this, &DolphinViewContainer::slotPlacesModelChanged);

    QApplication::instance()->installEventFilter(this);

    // Update the view with the current state of the filter bar (from the state config)
    m_view->setFilterMode(m_filterBar->filterMode());
    m_view->setFilterCaseSensitive(m_filterBar->isCaseSensitive());
}

DolphinViewContainer::~DolphinViewContainer() = default;

QUrl DolphinViewContainer::url() const
{
    return m_view->url();
}

KFileItem DolphinViewContainer::rootItem() const
{
    return m_view->rootItem();
}

void DolphinViewContainer::setActive(bool active)
{
    if (m_urlNavigatorConnected) {
        m_urlNavigatorConnected->setActive(active);
    }
    m_view->setActive(active);
}

bool DolphinViewContainer::isActive() const
{
    return m_view->isActive();
}

void DolphinViewContainer::setGrabFocusOnUrlChange(bool grabFocus)
{
    m_grabFocusOnUrlChange = grabFocus;
}

const DolphinUrlNavigator *DolphinViewContainer::urlNavigator() const
{
    return m_urlNavigatorConnected;
}

DolphinUrlNavigator *DolphinViewContainer::urlNavigator()
{
    return m_urlNavigatorConnected;
}

const DolphinUrlNavigator *DolphinViewContainer::urlNavigatorInternalWithHistory() const
{
    return m_urlNavigator.get();
}

DolphinUrlNavigator *DolphinViewContainer::urlNavigatorInternalWithHistory()
{
    return m_urlNavigator.get();
}

const DolphinView *DolphinViewContainer::view() const
{
    return m_view;
}

DolphinView *DolphinViewContainer::view()
{
    return m_view;
}

void DolphinViewContainer::connectUrlNavigator(DolphinUrlNavigator *urlNavigator)
{
    Q_ASSERT(urlNavigator);
    Q_ASSERT(!m_urlNavigatorConnected);
    Q_ASSERT(m_urlNavigator.get() != urlNavigator);
    Q_ASSERT(m_view);

    urlNavigator->setLocationUrl(m_view->url());
    urlNavigator->setShowHiddenFolders(m_view->hiddenFilesShown());
    urlNavigator->setSortHiddenFoldersLast(m_view->sortHiddenLast());
    if (m_urlNavigatorVisualState) {
        urlNavigator->setVisualState(*m_urlNavigatorVisualState.get());
        m_urlNavigatorVisualState.reset();
    }
    urlNavigator->setActive(isActive());

    // Url changes are still done via m_urlNavigator.
    connect(urlNavigator, &DolphinUrlNavigator::urlChanged, m_urlNavigator.get(), &DolphinUrlNavigator::setLocationUrl);
    connect(urlNavigator, &DolphinUrlNavigator::urlsDropped, this, [=, this](const QUrl &destination, QDropEvent *event) {
        m_view->dropUrls(destination, event, urlNavigator->dropWidget());
    });
    // Aside from these, only visual things need to be connected.
    connect(m_view, &DolphinView::urlChanged, urlNavigator, &DolphinUrlNavigator::setLocationUrl);
    connect(urlNavigator, &DolphinUrlNavigator::activated, this, &DolphinViewContainer::activate);
    connect(urlNavigator, &DolphinUrlNavigator::requestToLoseFocus, m_view, [this]() {
        m_view->setFocus();
    });

    urlNavigator->setReadOnlyBadgeVisible(rootItem().isLocalFile() && !rootItem().isWritable());

    m_urlNavigatorConnected = urlNavigator;
}

void DolphinViewContainer::disconnectUrlNavigator()
{
    if (!m_urlNavigatorConnected) {
        return;
    }

    disconnect(m_urlNavigatorConnected, &DolphinUrlNavigator::urlChanged, m_urlNavigator.get(), &DolphinUrlNavigator::setLocationUrl);
    disconnect(m_urlNavigatorConnected, &DolphinUrlNavigator::urlsDropped, this, nullptr);
    disconnect(m_view, &DolphinView::urlChanged, m_urlNavigatorConnected, &DolphinUrlNavigator::setLocationUrl);
    disconnect(m_urlNavigatorConnected, &DolphinUrlNavigator::activated, this, &DolphinViewContainer::activate);
    disconnect(m_urlNavigatorConnected, &DolphinUrlNavigator::requestToLoseFocus, m_view, nullptr);

    m_urlNavigatorVisualState = m_urlNavigatorConnected->visualState();
    m_urlNavigatorConnected = nullptr;
}

void DolphinViewContainer::setSearchBarVisible(bool visible)
{
    if (!visible) {
        if (isSearchBarVisible()) {
            m_searchBar->setVisible(false, WithAnimation, Search::Bar::HideBehavior::KeepCurrentUrl);
        }
        return;
    }

    if (!m_searchBar) {
        m_searchBar = new Search::Bar(std::make_shared<const Search::DolphinQuery>(m_urlNavigator->locationUrl(), QUrl{} /** will be set below. */), this);
        connect(m_searchBar, &Search::Bar::urlChangeRequested, this, [this](const QUrl &url) {
            m_view->setViewPropertiesContext(isSearchUrl(url) ? QStringLiteral("search") : QString());
            setGrabFocusOnUrlChange(false); // Prevent loss of focus while typing or refining a search.
            setUrl(url);
            setGrabFocusOnUrlChange(true);
        });
        connect(m_searchBar, &Search::Bar::focusViewRequest, this, &DolphinViewContainer::requestFocus);
        connect(m_searchBar, &Search::Bar::showMessage, this, [this](const QString &message, KMessageWidget::MessageType messageType) {
            showMessage(message, messageType);
        });
        connect(m_searchBar,
                &Search::Bar::showInstallationProgress,
                m_statusBar,
                [this](const QString &currentlyRunningTaskTitle, int installationProgressPercent) {
                    m_statusBar->showProgress(currentlyRunningTaskTitle, installationProgressPercent, DolphinStatusBar::CancelLoading::Disallowed);
                });
        connect(m_searchBar, &Search::Bar::visibilityChanged, this, &DolphinViewContainer::searchBarVisibilityChanged);
        m_topLayout->addWidget(m_searchBar, positionFor.searchBar, 0);
    }

    m_searchBar->setVisible(true, WithAnimation);

    // The Search::Bar has been set visible but its state does not yet match with this view container or view.
    // The view might for example already be searching because it was opened with a search URL. The Search::Bar needs to be updated to show the parameters of
    // that search. And even if there is no search URL loaded in the view currently, we still need to figure out where the Search::Bar should be searching if
    // the user starts a search from there. Let's figure out the search location in this method and let the DolphinQuery constructor figure out the rest from
    // the current m_urlNavigator->locationUrl().
    for (int i = m_urlNavigator->historyIndex(); i < m_urlNavigator->historySize(); i++) {
        QUrl url = m_urlNavigator->locationUrl(i);
        if (isSearchUrl(url)) {
            // The previous location was a search URL. Try to see if that search URL has a valid search path so we keep searching in the same location.
            const auto searchPath = Search::DolphinQuery(url, QUrl{}).searchPath(); // DolphinQuery is great at extracting the search path from a search URL.
            if (searchPath.isValid()) {
                m_searchBar->updateStateToMatch(std::make_shared<const Search::DolphinQuery>(m_urlNavigator->locationUrl(), searchPath));
                return;
            }
        } else if (url.scheme() == QLatin1String("tags")) {
            continue; // We avoid setting a tags url as the backup search path because a DolphinQuery constructed from a tags url will already search tagged
                      // items everywhere.
        } else {
            m_searchBar->updateStateToMatch(std::make_shared<const Search::DolphinQuery>(m_urlNavigator->locationUrl(), url));
            return;
        }
    }
    // We could not find any URL fit for searching in the history. This might happen because this view only ever loaded a search which searches "Everywhere"
    // and therefore there is no specific search path to choose from. But the Search::Bar *needs* to know a search path because the user might switch from
    // searching "Everywhere" to "Here" and it is everybody's guess what "Here" is supposed to mean in that context… We'll simply fall back to the user's home
    // path for lack of a better option.
    m_searchBar->updateStateToMatch(std::make_shared<const Search::DolphinQuery>(m_urlNavigator->locationUrl(), QUrl::fromUserInput(QDir::homePath())));
}

bool DolphinViewContainer::isSearchBarVisible() const
{
    return m_searchBar && m_searchBar->isVisible() && m_searchBar->isEnabled();
}

void DolphinViewContainer::setFocusToSearchBar()
{
    Q_ASSERT(isSearchBarVisible());
    m_searchBar->selectAll();
}

void DolphinViewContainer::setSelectionModeEnabled(bool enabled, KActionCollection *actionCollection, SelectionMode::BottomBar::Contents bottomBarContents)
{
    const bool wasEnabled = m_view->selectionMode();
    m_view->setSelectionModeEnabled(enabled);

    if (!enabled) {
        if (!wasEnabled) {
            return; // nothing to do here
        }
        Q_ASSERT(m_selectionModeTopBar); // there is no point in disabling selectionMode when it wasn't even enabled once.
        Q_ASSERT(m_selectionModeBottomBar);
        m_selectionModeTopBar->setVisible(false, WithAnimation);
        m_selectionModeBottomBar->setVisible(false, WithAnimation);
        Q_EMIT selectionModeChanged(false);

        if (!QApplication::focusWidget() || m_selectionModeTopBar->isAncestorOf(QApplication::focusWidget())
            || m_selectionModeBottomBar->isAncestorOf(QApplication::focusWidget())) {
            m_view->setFocus();
        }
        return;
    }

    if (!m_selectionModeTopBar) {
        // Changing the location will disable selection mode.
        connect(m_urlNavigator.get(), &DolphinUrlNavigator::urlChanged, this, [this]() {
            setSelectionModeEnabled(false);
        });

        m_selectionModeTopBar = new SelectionMode::TopBar(this); // will be created hidden
        connect(m_selectionModeTopBar, &SelectionMode::TopBar::selectionModeLeavingRequested, this, [this]() {
            setSelectionModeEnabled(false);
        });
        m_topLayout->addWidget(m_selectionModeTopBar, positionFor.selectionModeTopBar, 0);
    }

    if (!m_selectionModeBottomBar) {
        m_selectionModeBottomBar = new SelectionMode::BottomBar(actionCollection, this);
        connect(m_view, &DolphinView::selectionChanged, this, [this](const KFileItemList &selection) {
            m_selectionModeBottomBar->slotSelectionChanged(selection, m_view->url());
        });
        connect(m_selectionModeBottomBar, &SelectionMode::BottomBar::error, this, &DolphinViewContainer::showErrorMessage);
        connect(m_selectionModeBottomBar, &SelectionMode::BottomBar::selectionModeLeavingRequested, this, [this]() {
            setSelectionModeEnabled(false);
        });
        m_topLayout->addWidget(m_selectionModeBottomBar, positionFor.selectionModeBottomBar, 0);
    }
    m_selectionModeBottomBar->resetContents(bottomBarContents);
    if (bottomBarContents == SelectionMode::BottomBar::GeneralContents) {
        m_selectionModeBottomBar->slotSelectionChanged(m_view->selectedItems(), m_view->url());
    }

    if (!wasEnabled) {
        m_selectionModeTopBar->setVisible(true, WithAnimation);
        m_selectionModeBottomBar->setVisible(true, WithAnimation);
        Q_EMIT selectionModeChanged(true);
    }
}

bool DolphinViewContainer::isSelectionModeEnabled() const
{
    const bool isEnabled = m_view->selectionMode();
    Q_ASSERT((!isEnabled
              // We can't assert that the bars are invisible only because the selection mode is disabled because the hide animation might still be playing.
              && (!m_selectionModeBottomBar || !m_selectionModeBottomBar->isEnabled() || !m_selectionModeBottomBar->isVisible()
                  || m_selectionModeBottomBar->contents() == SelectionMode::BottomBar::PasteContents))
             || (isEnabled && m_selectionModeTopBar
                 && m_selectionModeTopBar->isVisible()
                 // The bottom bar is either visible or was hidden because it has nothing to show in GeneralContents mode e.g. because no items are selected.
                 && m_selectionModeBottomBar
                 && (m_selectionModeBottomBar->isVisible() || m_selectionModeBottomBar->contents() == SelectionMode::BottomBar::GeneralContents)));
    return isEnabled;
}

void DolphinViewContainer::slotSplitTabDisabled()
{
    if (m_selectionModeBottomBar) {
        m_selectionModeBottomBar->slotSplitTabDisabled();
    }
}

void DolphinViewContainer::showMessage(const QString &message, KMessageWidget::MessageType messageType, std::initializer_list<QAction *> buttonActions)
{
    if (message.isEmpty()) {
        return;
    }

    m_messageWidget->setText(message);

    // TODO: wrap at arbitrary character positions once QLabel can do this
    // https://bugreports.qt.io/browse/QTBUG-1276
    m_messageWidget->setWordWrap(true);
    m_messageWidget->setMessageType(messageType);

    const QList<QAction *> previousMessageWidgetActions = m_messageWidget->actions();
    for (auto action : previousMessageWidgetActions) {
        m_messageWidget->removeAction(action);
    }
    for (QAction *action : buttonActions) {
        m_messageWidget->addAction(action);
    }

    m_messageWidget->setWordWrap(false);
    const int unwrappedWidth = m_messageWidget->sizeHint().width();
    m_messageWidget->setWordWrap(unwrappedWidth > size().width());

    if (m_messageWidget->isVisible()) {
        m_messageWidget->hide();
    }
    m_messageWidget->animatedShow();

#ifndef QT_NO_ACCESSIBILITY
    if (QAccessible::isActive() && isActive()) {
        // To announce the new message keyboard focus must be moved to the message label. However, we do not have direct access to the label that is internal
        // to the KMessageWidget. Instead we setFocus() on the KMessageWidget and trust that it has set correct focus handling.
        m_messageWidget->setFocus();
    }
#endif
}

void DolphinViewContainer::showProgress(const QString &currentlyRunningTaskTitle, int progressPercent)
{
    m_statusBar->showProgress(currentlyRunningTaskTitle, progressPercent, DolphinStatusBar::CancelLoading::Disallowed);
}

void DolphinViewContainer::readSettings()
{
    // The startup settings should (only) get applied if they have been
    // modified by the user. Otherwise keep the (possibly) different current
    // setting of the filterbar.
    if (GeneralSettings::modifiedStartupSettings()) {
        setFilterBarVisible(GeneralSettings::filterBar());
    }

    m_view->readSettings();
    m_statusBar->readSettings();
}

bool DolphinViewContainer::isFilterBarVisible() const
{
    return m_filterBar->isEnabled(); // Gets disabled in AnimatedHeightWidget while animating towards a hidden state.
}

QString DolphinViewContainer::placesText() const
{
    QString text;

    if (isSearchBarVisible() && m_searchBar->isSearchConfigured()) {
        text = m_searchBar->queryTitle();
    } else {
        text = url().adjusted(QUrl::StripTrailingSlash).fileName();
        if (text.isEmpty()) {
            text = url().host();
        }
        if (text.isEmpty()) {
            text = url().scheme();
        }
    }

    return text;
}

void DolphinViewContainer::reload()
{
    // dolphin-ng: the list of what happened lately is brought up to date in place: it does not blank, and what was
    // selected or being read stays
    if (!m_view->ngUpdateRecent()) {
        view()->reload();
    }
    // (the list of what happened lately in its own view: read again too)
    if (auto *recentView = m_view->findChild<NgRecentView *>(QString(), Qt::FindDirectChildrenOnly); recentView && recentView->isVisible()) {
        recentView->refresh();
    }
    m_messageWidget->hide();
    m_statusBar->updateSpaceInfo();
}

QString DolphinViewContainer::captionWindowTitle() const
{
    if (GeneralSettings::showFullPathInTitlebar() && (!isSearchBarVisible() || !m_searchBar->isSearchConfigured())) {
        if (!url().isLocalFile()) {
            return url().adjusted(QUrl::StripTrailingSlash).toString();
        }
        return url().adjusted(QUrl::StripTrailingSlash).path();
    } else {
        return DolphinViewContainer::caption();
    }
}

QString DolphinViewContainer::caption() const
{
    // see KUrlNavigatorPrivate::firstButtonText().
    if (url().path().isEmpty() || url().path() == QLatin1Char('/')) {
        QUrlQuery query(url());
        const QString title = query.queryItemValue(QStringLiteral("title"), QUrl::FullyDecoded);
        if (!title.isEmpty()) {
            return title;
        }
    }

    if (isSearchBarVisible() && m_searchBar->isSearchConfigured()) {
        return m_searchBar->queryTitle();
    }

    KFilePlacesModel *placesModel = DolphinPlacesModelSingleton::instance().placesModel();

    // dolphin-ng: the list of what happened lately is shown from the place "Recent Files": its name
    if (url().scheme() == QLatin1String("ngrecent")) {
        const QModelIndex place = placesModel->closestItem(QUrl(QStringLiteral("recentlyused:/files")));
        return place.isValid() ? placesModel->text(place) : ngTr("Recent", "Recenti");
    }

    QModelIndex url_index = placesModel->closestItem(url());

    if (url_index.isValid() && placesModel->url(url_index).matches(url(), QUrl::StripTrailingSlash)) {
        return placesModel->text(url_index);
    }

    if (!url().isLocalFile()) {
        QUrl adjustedUrl = url().adjusted(QUrl::StripTrailingSlash);
        QString caption;
        if (!adjustedUrl.fileName().isEmpty()) {
            caption = adjustedUrl.fileName();
        } else if (!adjustedUrl.path().isEmpty() && adjustedUrl.path() != "/") {
            caption = adjustedUrl.path();
        } else if (!adjustedUrl.host().isEmpty()) {
            caption = adjustedUrl.host();
        } else {
            caption = adjustedUrl.toString();
        }
        return caption;
    }

    QString fileName = url().adjusted(QUrl::StripTrailingSlash).fileName();
    if (fileName.isEmpty()) {
        fileName = '/';
    }

    return fileName;
}

void DolphinViewContainer::setUrl(const QUrl &newUrl)
{
    if (newUrl != m_urlNavigator->locationUrl()) {
        m_urlNavigator->setLocationUrl(newUrl);
        if (m_searchBar && !Search::isSupportedSearchScheme(newUrl.scheme())) {
            m_searchBar->setSearchPath(newUrl);
        }
    }
}

void DolphinViewContainer::setFilterBarVisible(bool visible)
{
    Q_ASSERT(m_filterBar);
    if (visible) {
        m_view->hideToolTip(ToolTipManager::HideBehavior::Instantly);
        m_filterBar->setVisible(true, WithAnimation);
        m_filterBar->setFocus();
        m_filterBar->selectAll();
        Q_EMIT showFilterBarChanged(true);
    } else {
        closeFilterBar();
    }
}

void DolphinViewContainer::delayedStatusBarUpdate()
{
    if (m_statusBarTimer->isActive() && (m_statusBarTimestamp.elapsed() > 2000)) {
        // No update of the statusbar has been done during the last 2 seconds,
        // although an update has been requested. Trigger an immediate update.
        m_statusBarTimer->stop();
        updateStatusBar();
    } else {
        // Invoke updateStatusBar() with a small delay. This assures that
        // when a lot of delayedStatusBarUpdates() are done in a short time,
        // no bottleneck is given.
        m_statusBarTimer->start();
    }
}

void DolphinViewContainer::updateStatusBar()
{
    m_statusBarTimestamp.start();
    m_view->requestStatusBarText();
    updateStatusBarGeometry();
}

void DolphinViewContainer::slotDirectoryLoadingStarted()
{
    if (isSearchUrl(url())) {
        // Search KIO-slaves usually don't provide any progress information. Give
        // a hint to the user that a searching is done:
        updateStatusBar();
        m_statusBar->showProgress(i18nc("@info", "Searching…"), -1);
    } else {
        // Trigger an undetermined progress indication. The progress
        // information in percent will be triggered by the percent() signal
        // of the directory lister later.
        m_statusBar->showProgress(QString(), -1);
    }

    if (m_urlNavigatorConnected) {
        m_urlNavigatorConnected->setReadOnlyBadgeVisible(false);
    }
}

void DolphinViewContainer::slotDirectoryLoadingCompleted()
{
    m_statusBar->showProgress(QString(), 100);

    if (isSearchUrl(url()) && m_view->itemsCount() == 0) {
        // The dir lister has been completed on a Baloo-URI and no items have been found. Instead
        // of showing the default status bar information ("0 items") a more helpful information is given:
        m_statusBar->setDefaultText(i18nc("@info:status", "No items found."));
    } else {
        updateStatusBar();
    }

    if (m_urlNavigatorConnected) {
        m_urlNavigatorConnected->setReadOnlyBadgeVisible(rootItem().isLocalFile() && !rootItem().isWritable());
    }

    // Update admin bar visibility
    if (m_view->url().scheme() == QStringLiteral("admin")) {
        if (!m_adminBar) {
            m_adminBar = new Admin::Bar(this);
            m_topLayout->addWidget(m_adminBar, positionFor.adminBar, 0);
        }
        m_adminBar->setVisible(true, WithAnimation);
    } else if (m_adminBar) {
        m_adminBar->setVisible(false, WithAnimation);
    }
}

void DolphinViewContainer::slotDirectoryLoadingCanceled()
{
    m_statusBar->showProgress(QString(), 100);
}

void DolphinViewContainer::slotUrlIsFileError(const QUrl &url)
{
    const KFileItem item(url);

    setUrl(KIO::upUrl(item.url()));

    if (!m_openAsFile) {
        m_openAsFile = [this, item] {
            auto action = new QAction(i18nc("@action", "Open as File"), this);
            connect(action, &QAction::triggered, this, [this, item]() {
                m_messageWidget->animatedHide();

                // Find out if the file can be opened in the view (for example, this is the
                // case if the file is an archive). The mime type must be known for that.
                item.determineMimeType();
                const QUrl &folderUrl = DolphinView::openItemAsFolderUrl(item, true);
                if (!folderUrl.isEmpty()) {
                    setUrl(folderUrl);
                } else {
                    slotItemActivated(item);
                }
            });
            return action;
        }();
    }
    showMessage(xi18nc("@info", "Trying to open a file as a folder: <filename>%1</filename>", item.url().toString()), KMessageWidget::Error, {m_openAsFile});
}

void DolphinViewContainer::slotItemActivated(const KFileItem &item)
{
    // It is possible to activate items on inactive views by
    // drag & drop operations. Assure that activating an item always
    // results in an active view.
    m_view->setActive(true);

    const QUrl &url = DolphinView::openItemAsFolderUrl(item, GeneralSettings::browseThroughArchives());
    if (!url.isEmpty()) {
        const auto modifiers = QGuiApplication::keyboardModifiers();
        // keep in sync with KUrlNavigator::slotNavigatorButtonClicked
        if (modifiers & Qt::ControlModifier && modifiers & Qt::ShiftModifier) {
            Q_EMIT activeTabRequested(url);
        } else if (modifiers & Qt::ControlModifier) {
            Q_EMIT tabRequested(url);
        } else if (modifiers & Qt::ShiftModifier) {
            Dolphin::openNewWindow({KFilePlacesModel::convertedUrl(url)}, this);
        } else {
            setUrl(url);
        }
        return;
    }

    KIO::OpenUrlJob *job = new KIO::OpenUrlJob(item.targetUrl(), item.mimetype());
    // Auto*Warning*Handling, errors are put in a KMessageWidget by us in slotOpenUrlFinished.
    job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoWarningHandlingEnabled, this));
    job->setShowOpenOrExecuteDialog(true);
    connect(job, &KIO::OpenUrlJob::finished, this, &DolphinViewContainer::slotOpenUrlFinished);
    job->start();
}

void DolphinViewContainer::slotfileMiddleClickActivated(const KFileItem &item)
{
    KService::List services = KApplicationTrader::queryByMimeType(item.mimetype());
    const auto modifiers = QGuiApplication::keyboardModifiers();

    int indexOfAppToOpenFileWith = 1;
    if (modifiers & Qt::ShiftModifier) {
        indexOfAppToOpenFileWith = 2;
    }

    // executable scripts
    auto mimeType = item.currentMimeType();
    if (item.isLocalFile() && mimeType.inherits(QStringLiteral("application/x-executable")) && mimeType.inherits(QStringLiteral("text/plain"))
        && item.isExecutable()) {
        KConfigGroup cfgGroup(KSharedConfig::openConfig(QStringLiteral("kiorc")), QStringLiteral("Executable scripts"));
        const QString value = cfgGroup.readEntry("behaviourOnLaunch", "alwaysAsk");

        // in case KIO::WidgetsOpenOrExecuteFileHandler::promptUserOpenOrExecute would not open the file
        if (value != QLatin1String("open")) {
            --indexOfAppToOpenFileWith;
        }
    }

    if (services.length() >= indexOfAppToOpenFileWith + 1) {
        const auto &service = services.at(indexOfAppToOpenFileWith);

        KIO::ApplicationLauncherJob *job = new KIO::ApplicationLauncherJob(service, this);
        job->setUrls({item.targetUrl()});

        job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, this));
        connect(job, &KIO::OpenUrlJob::finished, this, &DolphinViewContainer::slotOpenUrlFinished);
        job->start();
    } else {
        // If no 2nd or 3rd service available, try to open archives in new tabs, regardless of the "Browse compressed files as folders" setting.
        const QUrl &url = DolphinView::openItemAsFolderUrl(item);
        if (!url.isEmpty()) {
            // keep in sync with KUrlNavigator::slotNavigatorButtonClicked
            if (modifiers & Qt::ShiftModifier) {
                Q_EMIT activeTabRequested(url);
            } else {
                Q_EMIT tabRequested(url);
            }
        }
    }
}

void DolphinViewContainer::slotItemsActivated(const KFileItemList &items)
{
    Q_ASSERT(items.count() >= 2);

    KFileItemActions fileItemActions(this);
    fileItemActions.runPreferredApplications(items);
}

void DolphinViewContainer::showItemInfo(const KFileItem &item)
{
    if (item.isNull()) {
        m_statusBar->setHoveredItemText(QString());
    } else {
        m_statusBar->setHoveredItemText(item.getStatusBarInfo());
    }
}

void DolphinViewContainer::closeFilterBar()
{
    m_filterBar->closeFilterBar();
    m_view->setFocus();
    Q_EMIT showFilterBarChanged(false);
}

void DolphinViewContainer::clearFilterBar()
{
    m_filterBar->clearIfUnlocked();
}

void DolphinViewContainer::setNameFilter(const QString &nameFilter)
{
    m_view->hideToolTip(ToolTipManager::HideBehavior::Instantly);
    m_view->setNameFilter(nameFilter);
    delayedStatusBarUpdate();
}

void DolphinViewContainer::setFilterMode(const KFileItemModelFilter::FilterMode mode)
{
    m_view->setFilterMode(mode);
    delayedStatusBarUpdate();
}

void DolphinViewContainer::setFilterCaseSensitive(const bool caseSensitive)
{
    m_view->setFilterCaseSensitive(caseSensitive);
    delayedStatusBarUpdate();
}

void DolphinViewContainer::activate()
{
    setActive(true);
}

void DolphinViewContainer::slotUrlNavigatorLocationAboutToBeChanged(const QUrl &)
{
    saveViewState();
}

void DolphinViewContainer::slotUrlNavigatorLocationChanged(const QUrl &url)
{
    if (m_urlNavigatorConnected) {
        m_urlNavigatorConnected->slotReturnPressed();
    }

    if (KProtocolManager::supportsListing(url)) {
        if (isSearchUrl(url)) {
            setSearchBarVisible(true);
        } else if (m_searchBar && m_searchBar->isSearchConfigured()) {
            // Hide the search bar because it shows an outdated search which the user does not care about anymore.
            setSearchBarVisible(false);
        }

        m_view->setUrl(url);
        tryRestoreViewState();

        if (m_grabFocusOnUrlChange && isActive()) {
            // When an URL has been entered, the view should get the focus.
            // The focus must be requested asynchronously, as changing the URL might create
            // a new view widget.
            QTimer::singleShot(0, this, &DolphinViewContainer::requestFocus);
        }
    } else if (KProtocolManager::isSourceProtocol(url)) {
        if (url.scheme().startsWith(QLatin1String("http"))) {
            showMessage(i18nc("@info:status", // krazy:exclude=qmethods
                              "Dolphin does not support web pages, the web browser has been launched"),
                        KMessageWidget::Information);
        } else {
            showMessage(i18nc("@info:status", "Protocol not supported by Dolphin, default application has been launched"), KMessageWidget::Information);
        }

        QDesktopServices::openUrl(url);
        redirect(QUrl(), m_urlNavigator->locationUrl(1));
    } else {
        if (!url.scheme().isEmpty()) {
            showMessage(i18nc("@info:status", "Invalid protocol '%1'", url.scheme()), KMessageWidget::Error);
        } else {
            showMessage(i18nc("@info:status", "Invalid protocol"), KMessageWidget::Error);
        }
        m_urlNavigator->goBack();
    }
}

void DolphinViewContainer::slotUrlSelectionRequested(const QUrl &url)
{
    m_view->markUrlsAsSelected({url});
    m_view->markUrlAsCurrent(url); // makes the item scroll into view
}

void DolphinViewContainer::disableUrlNavigatorSelectionRequests()
{
    disconnect(m_urlNavigator.get(), &KUrlNavigator::urlSelectionRequested, this, &DolphinViewContainer::slotUrlSelectionRequested);
}

void DolphinViewContainer::enableUrlNavigatorSelectionRequests()
{
    connect(m_urlNavigator.get(), &KUrlNavigator::urlSelectionRequested, this, &DolphinViewContainer::slotUrlSelectionRequested);
}

void DolphinViewContainer::redirect(const QUrl &oldUrl, const QUrl &newUrl)
{
    Q_UNUSED(oldUrl)
    const bool block = m_urlNavigator->signalsBlocked();
    m_urlNavigator->blockSignals(true);

    // Assure that the location state is reset for redirection URLs. This
    // allows to skip redirection URLs when going back or forward in the
    // URL history.
    m_urlNavigator->saveLocationState(QByteArray());
    m_urlNavigator->setLocationUrl(newUrl);
    setSearchBarVisible(isSearchUrl(newUrl));

    m_urlNavigator->blockSignals(block);

    // Before emitting `urlChanged`, temporarily disconnect the `activated` signal to avoid activation of `DolphinViewContainer`.
    bool blockActivation = m_urlNavigatorConnected && !isActive();
    if (blockActivation) {
        disconnect(m_urlNavigatorConnected, &DolphinUrlNavigator::activated, this, &DolphinViewContainer::activate);
    }

    Q_EMIT m_view->urlChanged(newUrl);

    if (blockActivation) {
        connect(m_urlNavigatorConnected, &DolphinUrlNavigator::activated, this, &DolphinViewContainer::activate);

        // Force inactivate `DolphinUrlNavigator`.
        m_urlNavigatorConnected->setActive(false);
    }
}

void DolphinViewContainer::requestFocus()
{
    m_view->setFocus();
}

void DolphinViewContainer::stopDirectoryLoading()
{
    m_view->stopLoading();
    m_statusBar->showProgress(QString(), 100);
}

void DolphinViewContainer::slotStatusBarZoomLevelChanged(int zoomLevel)
{
    m_view->setZoomLevel(zoomLevel);
}

bool DolphinViewContainer::isTopMostExistingParentFolderWritable(QUrl url)
{
    Q_ASSERT(url.isLocalFile());

    while (!url.toLocalFile().isEmpty()) {
        url = url.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash);

        QFileInfo info(url.toLocalFile());

        if (info.exists()) {
            return info.isWritable();
        } else if (info.isSymLink()) {
            return false;
        }
    }
    return false;
}

void DolphinViewContainer::slotErrorMessageFromView(const QString &message, const int kioErrorCode)
{
    if (kioErrorCode == KIO::ERR_CANNOT_ENTER_DIRECTORY && m_view->url().scheme() == QStringLiteral("file")
        && KProtocolInfo::isKnownProtocol(QStringLiteral("admin")) && !rootItem().isReadable()) {
        // Explain to users that they need authentication to see the folder contents.
        if (!m_authorizeToEnterFolderAction) { // This code is similar to parts of Admin::Bar::hideTheNextTimeAuthorizationExpires().
            // We should not simply use the actAsAdminAction() itself here because that one always refers to the active view instead of this->m_view.
            auto actAsAdminAction = Admin::WorkerIntegration::FriendAccess::actAsAdminAction();
            m_authorizeToEnterFolderAction = new QAction{actAsAdminAction->icon(), actAsAdminAction->text(), this};
            m_authorizeToEnterFolderAction->setToolTip(actAsAdminAction->toolTip());
            m_authorizeToEnterFolderAction->setWhatsThis(actAsAdminAction->whatsThis());
            connect(m_authorizeToEnterFolderAction, &QAction::triggered, this, [this, actAsAdminAction]() {
                setActive(true);
                actAsAdminAction->trigger();
            });
        }
        showMessage(i18nc("@info", "Authorization required to enter this folder."), KMessageWidget::Error, {m_authorizeToEnterFolderAction});
        return;
    } else if (kioErrorCode == KIO::ERR_DOES_NOT_EXIST && m_view->url().isLocalFile()) {
        if (!m_createFolderAction) {
            m_createFolderAction = new QAction(this);
            m_createFolderAction->setText(i18nc("@action", "Create missing folder"));
            m_createFolderAction->setIcon(QIcon::fromTheme(QStringLiteral("folder-new")));
            connect(m_createFolderAction, &QAction::triggered, this, [this](bool) {
                KIO::MkpathJob *job = KIO::mkpath(m_view->url());
                KIO::FileUndoManager::self()->recordJob(KIO::FileUndoManager::Mkpath, {}, m_view->url(), job);
                connect(job, &KJob::result, this, [this](KJob *job) {
                    if (job->error()) {
                        showErrorMessage(job->errorString());
                    } else {
                        m_view->reload();
                        m_messageWidget->animatedHide();
                    }
                });
            });
        }
        if (isTopMostExistingParentFolderWritable(m_view->url())) {
            m_createFolderAction->setEnabled(true);
            m_createFolderAction->setToolTip(i18nc("@info:tooltip", "Create the folder at this path and open it"));
        } else {
            m_createFolderAction->setEnabled(false);
            m_createFolderAction->setToolTip(i18nc("@info:tooltip", "You do not have permission to create the folder"));
        }
        showMessage(message, KMessageWidget::Error, {m_createFolderAction});
        return;
    }
    Q_EMIT showErrorMessage(message);
}

void DolphinViewContainer::showErrorMessage(const QString &message)
{
    showMessage(message, KMessageWidget::Error);
}

void DolphinViewContainer::slotPlacesModelChanged()
{
    if (!GeneralSettings::showFullPathInTitlebar()) {
        Q_EMIT captionChanged();
    }
}

void DolphinViewContainer::slotHiddenFilesShownChanged(bool showHiddenFiles)
{
    if (m_urlNavigatorConnected) {
        m_urlNavigatorConnected->setShowHiddenFolders(showHiddenFiles);
    }
}

void DolphinViewContainer::slotSortHiddenLastChanged(bool hiddenLast)
{
    if (m_urlNavigatorConnected) {
        m_urlNavigatorConnected->setSortHiddenFoldersLast(hiddenLast);
    }
}

void DolphinViewContainer::slotCurrentDirectoryRemoved()
{
    const QString location(url().toDisplayString(QUrl::PreferLocalFile));
    if (url().isLocalFile()) {
        const QString dirPath = url().toLocalFile();
        const QString newPath = getNearestExistingAncestorOfPath(dirPath);
        const QUrl newUrl = QUrl::fromLocalFile(newPath);
        // #473377: Delay changing the url to avoid modifying KCoreDirLister before KCoreDirListerCache::deleteDir() returns.
        QTimer::singleShot(0, this, [&, newUrl, location] {
            setUrl(newUrl);
            showMessage(xi18n("Current location changed, <filename>%1</filename> is no longer accessible.", location), KMessageWidget::Warning);
        });
    } else
        showMessage(xi18n("Current location changed, <filename>%1</filename> is no longer accessible.", location), KMessageWidget::Warning);
}

void DolphinViewContainer::slotOpenUrlFinished(KJob *job)
{
    if (job->error() && job->error() != KIO::ERR_USER_CANCELED) {
        showErrorMessage(job->errorString());
    }
}

void DolphinViewContainer::saveViewState()
{
    QByteArray locationState;
    QDataStream stream(&locationState, QIODevice::WriteOnly);
    m_view->saveState(stream);
    m_urlNavigator->saveLocationState(locationState);
}

void DolphinViewContainer::tryRestoreViewState()
{
    QByteArray locationState = m_urlNavigator->locationState();
    if (!locationState.isEmpty()) {
        QDataStream stream(&locationState, QIODevice::ReadOnly);
        m_view->restoreState(stream);
    }
}

QString DolphinViewContainer::getNearestExistingAncestorOfPath(const QString &path) const
{
    QDir dir(path);
    do {
        dir.setPath(QDir::cleanPath(dir.filePath(QStringLiteral(".."))));
    } while (!dir.exists() && !dir.isRoot());

    return dir.exists() ? dir.path() : QString{};
}

void DolphinViewContainer::updateStatusBarGeometry()
{
    if (!m_statusBar) {
        return;
    }
    if (GeneralSettings::showStatusBar() == GeneralSettings::EnumShowStatusBar::Small) {
        QRect statusBarRect(preferredSmallStatusBarGeometry());
        if (view()->layoutDirection() == Qt::RightToLeft) {
            const int splitterWidth = m_statusBar->clippingAmount();
            statusBarRect.setLeft(rect().width() - m_statusBar->width() + splitterWidth); // Add clipping amount.
        }
        // Move statusbar to bottomLeft, or bottomRight with right-to-left-layout.
        m_statusBar->setGeometry(statusBarRect);
        // Add 1 due to how qrect coordinates work.
        m_view->setStatusBarOffset(m_statusBar->geometry().height() - m_statusBar->clippingAmount() + 1);
    } else {
        m_view->setStatusBarOffset(0);
    }
}

bool DolphinViewContainer::eventFilter(QObject *object, QEvent *event)
{
    if (GeneralSettings::showStatusBar() == GeneralSettings::EnumShowStatusBar::Small && object == m_view) {
        switch (event->type()) {
        case QEvent::Resize: {
            m_statusBar->updateWidthToContent();
            break;
        }
        case QEvent::LayoutRequest: {
            m_statusBar->updateWidthToContent();
            break;
        }
        default:
            break;
        }
    }
    return false;
}

QRect DolphinViewContainer::preferredSmallStatusBarGeometry()
{
    // Add offset depending if horizontal scrollbar or filterbar is visible, we need to add 1 due to how QRect coordinates work.
    const int yPos = m_view->geometry().bottom() - m_view->horizontalScrollBarHeight() - m_statusBar->minimumHeight() + 1;
    QRect statusBarRect = rect().adjusted(0, yPos, 0, 0);
    return statusBarRect;
}

#include "moc_dolphinviewcontainer.cpp"

// dolphin-ng: a lightbox for pictures. It covers the Dolphin window with a dark veil and shows only the picture,
// as large as it fits; the wheel zooms, dragging pans, the arrow keys go to the previous and next picture of the
// folder, Esc or a click on the veil closes it. Animated pictures play.
class NgLightbox : public QWidget
{
public:
    explicit NgLightbox(DolphinView *view)
        : QWidget(view->window())
        , m_view(view)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setFocusPolicy(Qt::StrongFocus);
        m_image = new NgZoomImage(this);
        m_caption = new QLabel(this);
        m_caption->setAlignment(Qt::AlignCenter);
        m_caption->setStyleSheet(QStringLiteral("color: rgba(255, 255, 255, 0.85); background: transparent;"));
        m_close = new QToolButton(this);
        m_close->setText(QStringLiteral("✕"));
        m_close->setCursor(Qt::PointingHandCursor);
        m_close->setStyleSheet(QStringLiteral("QToolButton { color: white; background: rgba(255, 255, 255, 0.12); border: 0; border-radius: 16px; font-size: 15px; } QToolButton:hover { background: rgba(255, 255, 255, 0.24); }"));
        connect(m_close, &QToolButton::clicked, this, &QWidget::close);
        // dolphin-ng: a tab closed while its lightbox is open closes the lightbox too (its view is gone)
        connect(view, &QObject::destroyed, this, [this] {
            close();
        });
        window()->installEventFilter(this);
    }

    void open(const KFileItem &item)
    {
        if (!m_view) {
            close();
            return;
        }
        m_pictures.clear();
        m_pictureMimes.clear();
        const KFileItemList items = m_view->items();
        for (const KFileItem &candidate : items) {
            if (candidate.isDir() || !candidate.isLocalFile()) {
                continue;
            }
            const QString mime = m_view->ngDisplayMime(candidate);
            if (mime.startsWith(QLatin1String("image/"))) {
                m_pictures.append(candidate);
                m_pictureMimes.insert(candidate.url(), mime);
            }
        }
        m_current = qMax(0, m_pictures.indexOf(item));
        if (m_pictures.isEmpty()) {
            m_pictures.append(item);
            m_pictureMimes.insert(item.url(), m_view->ngDisplayMime(item));
        }
        place();
        show();
        raise();
        setFocus();
        load();
    }

protected:
    void place()
    {
        setGeometry(parentWidget()->rect());
        const int margin = 48;
        m_image->setGeometry(margin, margin, width() - 2 * margin, height() - 2 * margin - 28);
        m_caption->setGeometry(margin, height() - margin - 22, width() - 2 * margin, 24);
        m_close->setGeometry(width() - 44, 12, 32, 32);
    }
    void load()
    {
        const KFileItem item = m_pictures.at(m_current);
        const QString path = item.localPath();
        // (the type shown was cached when the lightbox opened: navigating after the view is gone must not touch it)
        const QString mime = m_pictureMimes.value(item.url(), item.mimetype());
        m_image->stopMovie();
        m_again = false;
        if (mime == QLatin1String("image/gif") || mime == QLatin1String("image/apng") || mime == QLatin1String("image/webp")) {
            m_image->setMovie(path);
        } else {
            if (m_reading) {
                m_again = true; // (one at a time: an arrow key held down goes through many)
                return;
            }
            m_reading = true;
            // (8000: a larger one needs more memory than Qt gives a picture, and was not shown at all)
            ngReadPicture(path, 8000, this, [this, item, number = m_current](const QImage &image, const QSize &size) {
                m_reading = false;
                if (number != m_current) {
                    if (m_again) {
                        load();
                    }
                    return;
                }
                m_image->setPixmap(QPixmap::fromImage(image));
                m_caption->setText(image.isNull() ? item.text() : QStringLiteral("%1  ·  %2 × %3").arg(item.text()).arg(size.width()).arg(size.height()));
                if (m_pictures.count() > 1) {
                    m_caption->setText(m_caption->text() + QStringLiteral("  ·  %1 / %2").arg(m_current + 1).arg(m_pictures.count()));
                }
            });
            return;
        }
        m_caption->setText(item.text());
    }
    void step(int by)
    {
        if (!m_view) {
            close();
            return;
        }
        if (m_pictures.count() > 1) {
            m_current = (m_current + by + m_pictures.count()) % m_pictures.count();
            load();
        }
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(8, 9, 11, 225));
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        if (!m_image->geometry().contains(event->pos())) {
            close(); // a click on the veil
        }
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        switch (event->key()) {
        case Qt::Key_Escape:
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            close();
            break;
        case Qt::Key_Left:
        case Qt::Key_Up:
            step(-1);
            break;
        case Qt::Key_Right:
        case Qt::Key_Down:
            step(1);
            break;
        default:
            QWidget::keyPressEvent(event);
        }
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == window() && event->type() == QEvent::Resize) {
            place();
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    QPointer<DolphinView> m_view;
    NgZoomImage *m_image;
    QLabel *m_caption;
    QToolButton *m_close;
    KFileItemList m_pictures;
    QHash<QUrl, QString> m_pictureMimes; // the display type of each picture, read while the view was alive
    int m_current = 0;
    bool m_reading = false; // a picture is being read
    bool m_again = false; // another one was asked for meanwhile
};

static void ngOpenLightbox(DolphinView *view, const KFileItem &item)
{
    (new NgLightbox(view))->open(item);
}

void DolphinViewContainer::ngShowLightbox(const KFileItem &item)
{
    ngOpenLightbox(m_view, item);
}

// dolphin-ng: the filters of the sort bar again, as a section at the bottom of the sidebar: a title pill and one
// row per kind of file with its count; the active one sits on a pill, a click chooses it.
class NgFilterPanel : public QWidget
{
    // dolphin-ng: the sections at the bottom of the sidebar: what is pinned to the top of its folder
    // (SIDEBAR_PINNED=hide switches it off), then the filters of the view (SIDEBAR_FILTERS=hide)
public:
    // part: 0 both sections, 1 the pinned items only, 2 the filters only (the sidebar orders them one by one)
    NgFilterPanel(NgSortBar *bar, QWidget *parent, std::function<void(const QUrl &)> open, int part = 0)
        : QWidget(parent)
        , m_bar(bar)
        , m_open(std::move(open))
        , m_part(part)
    {
        if (bar && m_open) {
            bar->onOpenUrl = m_open; // ("Yours" and "Automatic" in the recent list are two lists, not a filter)
        }
        setAttribute(Qt::WA_NoSystemBackground);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        // several panels listen to the same bar: each one adds itself to the chain
        bar->onFiltersChanged = [this, previous = bar->onFiltersChanged] {
            if (previous) {
                previous();
            }
            refresh();
        };
        connect(NgSettings::instance(), &NgSettings::changed, this, [this] {
            refresh(); // a section switched on or off
        });
        connect(NgPins::self(), &NgPins::changed, this, [this] {
            refresh();
        });
        NgPins::self()->prune(); // what was deleted or unpinned while Dolphin was closed
        refresh();
    }

    void refresh()
    {
        m_entries = m_bar ? m_bar->filters() : QList<NgSortBar::FilterEntry>();
        const bool filtersOff = ngSetting("SIDEBAR_FILTERS").toLower() == QLatin1String("hide");
        if (filtersOff || m_entries.count() < 2 || m_part == 1) {
            m_entries.clear();
        }
        // the pinned items: folders first, then files, each by name; no more than fit comfortably
        m_pins.clear();
        if (ngSetting("SIDEBAR_PINNED").toLower() != QLatin1String("hide") && m_part != 2) {
            const QStringList paths = NgPins::self()->paths();
            const QSet<QString> slow = NgPins::self()->onSlowMounts();
            QMimeDatabase mimes;
            for (const QString &path : paths) {
                const QFileInfo info(path);
                if (slow.contains(path)) {
                    // (not asked for: a server that does not answer would stop the window here. A name without an
                    // extension is taken for a folder)
                    const QMimeType byName = mimes.mimeTypeForFile(path, QMimeDatabase::MatchExtension);
                    Pin pin;
                    pin.path = path;
                    pin.name = info.fileName();
                    pin.isDir = byName.isDefault();
                    pin.icon = pin.isDir ? QStringLiteral("folder") : byName.iconName();
                    m_pins.append(pin);
                    continue;
                }
                if (!info.exists()) {
                    continue;
                }
                Pin pin;
                pin.path = path;
                pin.name = info.fileName();
                pin.isDir = info.isDir();
                pin.icon = pin.isDir ? QStringLiteral("folder") : mimes.mimeTypeForFile(info).iconName();
                m_pins.append(pin);
            }
            std::stable_sort(m_pins.begin(), m_pins.end(), [](const Pin &a, const Pin &b) {
                return a.isDir != b.isDir ? a.isDir : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
            });
            if (m_pins.count() > 10) {
                m_pins.resize(10);
            }
            // two pinned items with the same name: the folder each is in, in brackets (and the folders above it
            // while those are the same too)
            for (int i = 0; i < m_pins.count(); ++i) {
                QList<int> same;
                for (int j = 0; j < m_pins.count(); ++j) {
                    if (QFileInfo(m_pins.at(j).path).fileName().compare(QFileInfo(m_pins.at(i).path).fileName(), Qt::CaseInsensitive) == 0) {
                        same.append(j);
                    }
                }
                if (same.count() < 2 || same.first() != i) {
                    continue;
                }
                for (int depth = 1; depth <= 4; ++depth) {
                    QStringList where;
                    for (const int j : std::as_const(same)) {
                        const QStringList parts = QFileInfo(m_pins.at(j).path).absolutePath().split(QLatin1Char('/'), Qt::SkipEmptyParts);
                        where.append(parts.mid(qMax(0, int(parts.count()) - depth)).join(QLatin1Char('/')));
                    }
                    if (QSet<QString>(where.begin(), where.end()).count() == where.count() || depth == 4) {
                        for (int k = 0; k < same.count(); ++k) {
                            m_pins[same.at(k)].name = QFileInfo(m_pins.at(same.at(k)).path).fileName() + QStringLiteral(" (") + where.at(k) + QLatin1Char(')');
                        }
                        break;
                    }
                }
            }
        }
        const int wanted = pinsHeight() + filtersHeight();
        if (wanted == 0) {
            hide();
        } else {
            setFixedHeight(wanted);
            show();
        }
        update();
    }

protected:
    struct Pin {
        QString path;
        QString name;
        QString icon;
        bool isDir = false;
    };
    int rowHeight() const
    {
        return fontMetrics().height() + 8;
    }
    int titleHeight() const
    {
        return fontMetrics().height() + 4;
    }
    // a folded section keeps its title only (a click on the title folds and unfolds it)
    bool pinsFolded() const
    {
        return ngSectionCollapsed(QStringLiteral("pinned"));
    }
    bool filtersFolded() const
    {
        return ngSectionCollapsed(QStringLiteral("filters"));
    }
    // how much of a section's rows shows: 1 open, 0 folded, in between while it slides
    qreal pinsOpen() const
    {
        return m_slideKey == QLatin1String("pinned") ? m_slide : pinsFolded() ? 0.0 : 1.0;
    }
    qreal filtersOpen() const
    {
        return m_slideKey == QLatin1String("filters") ? m_slide : filtersFolded() ? 0.0 : 1.0;
    }
    int pinsHeight() const
    {
        if (m_pins.isEmpty()) {
            return 0;
        }
        return titleHeight() + qRound((6 + m_pins.count() * rowHeight()) * pinsOpen()) + (m_entries.isEmpty() ? 6 : 14);
    }
    int filtersHeight() const
    {
        return m_entries.isEmpty() ? 0 : titleHeight() + qRound((6 + m_entries.count() * rowHeight()) * filtersOpen()) + 6;
    }
    // fold or open a section, sliding: folding slides first and folds at the end; opening opens first and slides
    void slide(const QString &key)
    {
        if (m_slideAnim && m_slideAnim->state() == QAbstractAnimation::Running) {
            m_slideAnim->setCurrentTime(m_slideAnim->duration());
        }
        const bool folding = !ngSectionCollapsed(key);
        m_slideKey = key;
        m_slide = folding ? 1.0 : 0.0;
        if (!folding) {
            ngToggleSection(key);
        }
        if (!m_slideAnim) {
            m_slideAnim = new QVariantAnimation(this);
            m_slideAnim->setDuration(180);
            m_slideAnim->setEasingCurve(QEasingCurve::OutCubic);
        }
        m_slideAnim->disconnect(this, nullptr);
        connect(m_slideAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            m_slide = value.toReal();
            setFixedHeight(qMax(1, pinsHeight() + filtersHeight()));
            update();
        });
        connect(m_slideAnim, &QAbstractAnimation::finished, this, [this, key, folding] {
            m_slideKey.clear();
            m_slide = 1.0;
            if (folding) {
                ngToggleSection(key); // refresh() follows
            } else {
                setFixedHeight(qMax(1, pinsHeight() + filtersHeight()));
                update();
            }
        });
        m_slideAnim->setStartValue(folding ? 1.0 : 0.0);
        m_slideAnim->setEndValue(folding ? 0.0 : 1.0);
        m_slideAnim->start();
    }
    // the title pills: the label, the arrow, and when folded how many entries are inside
    QRectF titleRect(qreal y, const QString &label, int count, bool folded) const
    {
        QFont titleFont = font();
        titleFont.setPointSizeF(titleFont.pointSizeF() * 0.84);
        titleFont.setWeight(QFont::DemiBold);
        const QFontMetrics titleMetrics(titleFont);
        const int extra = folded ? titleMetrics.horizontalAdvance(QStringLiteral(" %1").arg(count)) + 4 : 0;
        return QRectF(0, y, titleMetrics.horizontalAdvance(label) + 20 + 14 + extra, titleHeight());
    }
    QRectF pinsTitle() const
    {
        return m_pins.isEmpty() ? QRectF() : titleRect(0, ngTr("Pinned", "Fissati"), m_pins.count(), pinsFolded());
    }
    QRectF filtersTitle() const
    {
        return m_entries.isEmpty() ? QRectF() : titleRect(pinsHeight(), ngTr("Filters", "Filtri"), m_entries.count(), filtersFolded());
    }
    // hit test: a pinned row (0...), a filter row (1000...), or -1
    int rowAt(const QPoint &pos) const
    {
        if (pinsTitle().contains(pos)) {
            return -2;
        }
        if (filtersTitle().contains(pos)) {
            return -3;
        }
        if (!m_pins.isEmpty() && pinsOpen() >= 1.0) {
            const int top = titleHeight() + 6;
            if (pos.y() >= top && pos.y() < top + m_pins.count() * rowHeight()) {
                return (pos.y() - top) / rowHeight();
            }
        }
        if (!m_entries.isEmpty() && filtersOpen() >= 1.0) {
            const int top = pinsHeight() + titleHeight() + 6;
            if (pos.y() >= top) {
                const int row = (pos.y() - top) / rowHeight();
                return row < m_entries.count() ? 1000 + row : -1;
            }
        }
        return -1;
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool dark = ngIsDark(palette());
        const QColor text = palette().color(QPalette::WindowText);
        // (Aurora: the veil of every other surface, no edges, the accent for the filter that is on)
        const QColor veil = ngAurora() ? ngAuroraVeil(dark, true) : dark ? QColor(255, 255, 255, 30) : QColor(0, 0, 0, 22);
        const QColor edge = ngAurora() ? QColor(0, 0, 0, 0) : dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 30);
        QColor dim = text;
        dim.setAlphaF(0.6);
        // on glass, the text shadow of the rest of the sidebar (see DolphinMainWindow::ngApplyTextHalo)
        const bool halo = ngSidebarHalo();
        auto drawText = [&painter, halo](const QRectF &rect, int flags, const QString &label, qreal strength = 1.0) {
            if (halo) {
                ngPaintTextHalo(
                    &painter,
                    painter.pen().color(),
                    [&](const QPointF &offset) {
                        painter.drawText(rect.translated(offset), flags, label);
                    },
                    strength);
            }
            painter.drawText(rect, flags, label);
        };
        auto drawIcon = [&painter, halo, this, text](const QIcon &icon, const QRect &rect) {
            if (halo) {
                const QImage shape = icon.pixmap(rect.size(), devicePixelRatioF()).toImage();
                ngPaintShapeHalo(&painter, shape, rect.topLeft(), text);
            }
            icon.paint(&painter, rect);
        };

        // a section title: a small pill like the section titles of the places
        auto title = [&](qreal y, const QString &label, int count, bool folded, bool hovered) {
            // (the font of the places' section titles above, so that every title of the sidebar is the same)
            QFont titleFont = font();
            titleFont.setPointSizeF(titleFont.pointSizeF() * 0.84);
            titleFont.setWeight(QFont::DemiBold);
            const QRectF pill = titleRect(y, label, count, folded);
            painter.setPen(QPen(hovered ? QColor(95, 168, 216, 150) : edge, 1));
            QColor ground = veil;
            if (hovered) {
                ground.setAlpha(qMin(255, veil.alpha() * 2));
            }
            painter.setBrush(ground);
            painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), pill.height() / 2.0, pill.height() / 2.0);
            ngDrawChevron(&painter, QRectF(pill.left() + 6, pill.top(), 12, pill.height()), folded, dim);
            painter.setFont(titleFont);
            painter.setPen(text);
            const QRectF textRect = pill.adjusted(18, 0, -8, 0);
            drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, label);
            if (folded) {
                painter.setPen(dim);
                drawText(textRect, Qt::AlignRight | Qt::AlignVCenter, QString::number(count), 0.5);
            }
            painter.setFont(font());
        };
        auto rowGround = [&](const QRectF &row, bool active, bool hovered) {
            if (active || hovered) {
                QColor fill = veil;
                fill.setAlpha(active ? veil.alpha() : veil.alpha() / 2);
                if (ngAurora()) {
                    fill = active ? ngAuroraSelection(palette(), hovered ? 0.08 : 0.0) : veil;
                }
                painter.setPen(active ? QPen(edge, 1) : QPen(Qt::NoPen));
                painter.setBrush(fill);
                painter.drawRoundedRect(row.adjusted(0.5, 1.5, -0.5, -1.5), (row.height() - 3) / 2.0, (row.height() - 3) / 2.0);
            }
        };

        if (!m_pins.isEmpty()) {
            title(0, ngTr("Pinned", "Fissati"), m_pins.count(), pinsFolded() && m_slideKey != QLatin1String("pinned"), m_hover == -2);
            const qreal open = pinsOpen();
            const int body = 6 + m_pins.count() * rowHeight();
            const int top = titleHeight() + 6 - qRound(body * (1.0 - open)); // the rows slide up under the title
            painter.save();
            painter.setClipRect(QRectF(0, titleHeight(), width(), qRound(body * open)));
            painter.setOpacity(open);
            for (int i = 0; i < (open > 0.0 ? m_pins.count() : 0); ++i) {
                const QRectF row(0, top + i * rowHeight(), width(), rowHeight());
                const Pin &pin = m_pins.at(i);
                rowGround(row, false, i == m_hover);
                const int side = qMin(16, int(row.height()) - 6);
                drawIcon(QIcon::fromTheme(pin.icon, QIcon::fromTheme(QStringLiteral("unknown"))), QRect(int(row.left()) + 12, int(row.center().y() - side / 2.0) + 1, side, side));
                painter.setPen(text);
                const QRectF labelRect = row.adjusted(12 + side + 8, 0, -12, 0);
                drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, painter.fontMetrics().elidedText(pin.name, Qt::ElideMiddle, qMax(0, int(labelRect.width()))));
            }
            painter.restore();
        }

        if (!m_entries.isEmpty()) {
            const int base = pinsHeight();
            title(base, ngTr("Filters", "Filtri"), m_entries.count(), filtersFolded() && m_slideKey != QLatin1String("filters"), m_hover == -3);
            const qreal open = filtersOpen();
            const int body = 6 + m_entries.count() * rowHeight();
            const int top = base + titleHeight() + 6 - qRound(body * (1.0 - open));
            painter.save();
            painter.setClipRect(QRectF(0, base + titleHeight(), width(), qRound(body * open)));
            painter.setOpacity(open);
            for (int i = 0; i < (open > 0.0 ? m_entries.count() : 0); ++i) {
                const QRectF row(0, top + i * rowHeight(), width(), rowHeight());
                const auto &entry = m_entries.at(i);
                rowGround(row, entry.active, 1000 + i == m_hover);
                const int side = qMin(16, int(row.height()) - 6);
                const QRect iconRect(int(row.left()) + 12, int(row.center().y() - side / 2.0) + 1, side, side);
                if (entry.active && ngAurora() && ngAuroraSelectionText(palette()) != text) {
                    // on the selection the icon takes the colour of the text there
                    QPixmap glyph = QIcon::fromTheme(entry.icon).pixmap(iconRect.size(), devicePixelRatioF());
                    QPainter tint(&glyph);
                    tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
                    tint.fillRect(glyph.rect(), ngAuroraSelectionText(palette()));
                    tint.end();
                    painter.drawPixmap(iconRect, glyph);
                } else if (entry.active) {
                    QIcon::fromTheme(entry.icon).paint(&painter, iconRect); // (on the selection: no shadow)
                } else {
                    drawIcon(QIcon::fromTheme(entry.icon), iconRect);
                }
                painter.setPen(entry.active && ngAurora() ? ngAuroraSelectionText(palette()) : text);
                // the count keeps its place on the right; the label gets what is left and is cut with an ellipsis
                const QString count = QString::number(entry.count);
                const int countWidth = painter.fontMetrics().horizontalAdvance(count);
                const QRectF labelRect = row.adjusted(12 + side + 8, 0, -14 - countWidth - 8, 0);
                const QString shown = painter.fontMetrics().elidedText(entry.label, Qt::ElideRight, qMax(0, int(labelRect.width())));
                if (entry.active) {
                    painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, shown); // (on the selection: no shadow)
                } else {
                    drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, shown);
                }
                painter.setPen(dim);
                if (entry.active) {
                    painter.drawText(row.adjusted(14, 0, -14, 0), Qt::AlignRight | Qt::AlignVCenter, count);
                } else {
                    drawText(row.adjusted(14, 0, -14, 0), Qt::AlignRight | Qt::AlignVCenter, count, 0.5);
                }
            }
            painter.restore();
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        const int row = rowAt(event->pos());
        if (row != m_hover) {
            m_hover = row;
            update();
            if (row >= 0 && row < 1000) {
                setToolTip(m_pins.at(row).path);
            } else if (row == -2 || row == -3) {
                const bool folded = row == -2 ? pinsFolded() : filtersFolded();
                setToolTip(folded ? ngTr("Click to show this section", "Clic per mostrare la sezione") : ngTr("Click to fold this section", "Clic per richiudere la sezione"));
            } else {
                setToolTip(QString());
            }
        }
    }
    void leaveEvent(QEvent *) override
    {
        m_hover = -1;
        update();
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        const int row = rowAt(event->pos());
        if ((row == -2 || row == -3) && event->button() == Qt::LeftButton) {
            slide(row == -2 ? QStringLiteral("pinned") : QStringLiteral("filters"));
            return;
        }
        if (row < 0) {
            return;
        }
        if (row >= 1000) {
            if (event->button() == Qt::LeftButton && m_bar) {
                m_bar->setFilter(m_entries.at(row - 1000).id);
            }
            return;
        }
        const Pin pin = m_pins.at(row);
        const QUrl url = QUrl::fromLocalFile(pin.path);
        if (event->button() == Qt::LeftButton) {
            if (pin.isDir) {
                if (m_open) {
                    m_open(url); // a folder opens in the view
                }
            } else {
                auto *job = new KIO::OpenUrlJob(url); // a file opens in its application
                job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, window()));
                job->start();
            }
        } else if (event->button() == Qt::RightButton) {
            QMenu menu(this);
            if (!pin.isDir && m_open) {
                menu.addAction(QIcon::fromTheme(QStringLiteral("folder-open")), ngTr("Show in its folder", "Mostra nella sua cartella"), this, [this, url] {
                    m_open(url.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash));
                });
            }
            menu.addAction(QIcon::fromTheme(QStringLiteral("window-unpin")), ngTr("Unpin from the Top", "Togli dall'alto"), this, [path = pin.path] {
                NgPins::self()->unpin(path);
            });
            menu.exec(event->globalPosition().toPoint());
        }
    }

private:
    QPointer<NgSortBar> m_bar;
    std::function<void(const QUrl &)> m_open;
    int m_part = 0;
    QList<NgSortBar::FilterEntry> m_entries;
    QList<Pin> m_pins;
    int m_hover = -1;
    QString m_slideKey; // the section sliding now
    qreal m_slide = 1.0;
    QVariantAnimation *m_slideAnim = nullptr;
};

QWidget *ngCreateFilterPanel(QWidget *sortBar, QWidget *parent, std::function<void(const QUrl &)> open, int part)
{
    auto *bar = dynamic_cast<NgSortBar *>(sortBar);
    return bar ? new NgFilterPanel(bar, parent, std::move(open), part) : nullptr;
}

void ngSortBarSetTrailingActions(QWidget *bar, const QList<QAction *> &actions)
{
    if (auto *sortBar = dynamic_cast<NgSortBar *>(bar)) {
        sortBar->setTrailingActions(actions);
    }
}

void ngSortBarSetRowHeight(QWidget *bar, int height)
{
    if (auto *sortBar = dynamic_cast<NgSortBar *>(bar)) {
        sortBar->setRowHeight(height);
    }
}

QWidget *ngSortBarFilterField(QWidget *bar)
{
    auto *sortBar = dynamic_cast<NgSortBar *>(bar);
    return sortBar ? sortBar->filterField() : nullptr;
}

void ngSortBarSetLeadingActions(QWidget *bar, const QList<QAction *> &actions)
{
    if (auto *sortBar = dynamic_cast<NgSortBar *>(bar)) {
        sortBar->setLeadingActions(actions);
    }
}

// dolphin-ng: the sort/filter bar of the window (see NgSortBar); it follows the active view
QWidget *ngCreateSortBar(QWidget *parent)
{
    return new NgSortBar(parent);
}

void ngSortBarFollow(QWidget *bar, DolphinView *view)
{
    if (auto *sortBar = dynamic_cast<NgSortBar *>(bar)) {
        sortBar->follow(view);
    }
}
