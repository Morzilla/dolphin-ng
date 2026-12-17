/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ngsettingspage.h"
#include "ngsettingswidgets.h"

#include "kitemviews/kitemlistwidget.h"
#include "dolphin_contentdisplaysettings.h"
#include "dolphin_generalsettings.h"
#include "dolphinplacesmodelsingleton.h"
#include "panels/places/placespanel.h"
#include "settings/viewmodes/dolphinfontrequester.h"
#include "settings/viewmodes/viewmodesettings.h"
#include "views/dolphinview.h"

#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QEvent>
#include <QListWidget>

#include <Solid/Device>

#include <KColorButton>
#include <KConfigGroup>
#include <KProtocolInfo>
#include <KSharedConfig>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <KUrlRequester>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QGridLayout>
#include <QPainter>
#include <QPainterPath>
#include <QStackedWidget>
#include <QToolButton>
#include <functional>
#include <QComboBox>
#include <QDesktopServices>
#include <QFile>
#include <QSettings>
#include <QUrl>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QPushButton>
#include <QStandardPaths>
#include <QFormLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QHBoxLayout>
#include <QLabel>
#include <KMessageWidget>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

// The labels are English, and Italian in an Italian session (ngTr), like the other dolphin-ng strings; they should go through i18n.

namespace
{
QSlider *percentSlider(QWidget *parent, int from, int to)
{
    auto *slider = new QSlider(Qt::Horizontal, parent);
    slider->setRange(from, to);
    slider->setTickPosition(QSlider::NoTicks);
    return slider;
}
// The blur behind the live sidebar is the compositor's: Better Blur keeps its strength (1-15) in
// kwinrc [Effect-blurplus], KWin's own blur in [Effect-blur].
KConfigGroup kwinBlurGroup()
{
    const KSharedConfig::Ptr config = KSharedConfig::openConfig(QStringLiteral("kwinrc"));
    return config->group(config->hasGroup(QStringLiteral("Effect-blurplus")) ? QStringLiteral("Effect-blurplus") : QStringLiteral("Effect-blur"));
}
void reloadKWinBlur()
{
    const QString kwin = QStringLiteral("org.kde.KWin"), path = QStringLiteral("/Effects"), iface = QStringLiteral("org.kde.kwin.Effects");
    const QStringList effects = {QStringLiteral("forceblur_x11"), QStringLiteral("forceblur"), QStringLiteral("blur")};
    for (const QString &effect : effects) {
        QDBusMessage call = QDBusMessage::createMethodCall(kwin, path, iface, QStringLiteral("reconfigureEffect"));
        call.setArguments({effect});
        QDBusConnection::sessionBus().asyncCall(call);
    }
}
}

using namespace NgSettingsUi;

// ---------------------------------------------------------------------------------------------------------
// dolphin-ng: the page is graphical. Every choice between looks is a row of tiles with a small drawing of the
// look, on/off options are switches, and a miniature of the window on the left follows the choices. The combo
// boxes and check boxes of the old page are still there, unseen, as the values the tiles and switches drive:
// loading, applying, the presets and the defaults keep working on them.
namespace
{
const QColor kindPdf(0xe0, 0x52, 0x4a), kindDoc(0x4a, 0x8f, 0xe0), kindSheet(0x4c, 0xaf, 0x6a), kindImage(0x5b, 0x7b, 0xb0), kindCode(0xc9, 0xa2, 0x4d),
    kindFolder(0x8f, 0x99, 0xa6);

// KDE gives every button a keyboard accelerator by putting "&" in its text; these widgets draw their own text
QString ngPlainText(QString text)
{
    return text.remove(QLatin1Char('&'));
}
QColor ngWithAlpha(QColor colour, qreal alpha)
{
    colour.setAlphaF(alpha);
    return colour;
}
void ngBar(QPainter &painter, const QRectF &rect, const QColor &colour)
{
    painter.setPen(Qt::NoPen);
    painter.setBrush(colour);
    painter.drawRoundedRect(rect, rect.height() / 2.0, rect.height() / 2.0);
}
// a picture standing for "an image": the same in the tiles and in the miniature
QBrush ngPictureBrush(const QRectF &rect)
{
    QLinearGradient gradient(rect.topLeft(), rect.bottomRight());
    gradient.setColorAt(0.0, QColor(0x3f, 0xb0, 0xc9));
    gradient.setColorAt(0.6, QColor(0x6b, 0x5f, 0xb5));
    gradient.setColorAt(1.0, QColor(0xe0, 0xa0, 0x3a));
    return gradient;
}
// what is behind the sidebar card: plain | image ("") | lava | live
QBrush ngBackdropBrush(const QString &side, const QRectF &rect, const QPalette &palette)
{
    if (side == QLatin1String("plain")) {
        return ngInk(palette, 0.08);
    }
    if (side == QLatin1String("live")) {
        return QColor(255, 255, 255, 40);
    }
    QLinearGradient gradient(rect.topLeft(), rect.bottomRight());
    if (side == QLatin1String("lava")) {
        gradient.setColorAt(0.0, QColor(0x1f, 0x7a, 0x78));
        gradient.setColorAt(0.5, QColor(0x2b, 0x2f, 0x5c));
        gradient.setColorAt(1.0, QColor(0xb3, 0x74, 0x2c));
    } else {
        gradient.setColorAt(0.0, QColor(0x47, 0x61, 0x7a));
        gradient.setColorAt(0.55, QColor(0x2b, 0x3a, 0x4d));
        gradient.setColorAt(1.0, QColor(0x5a, 0x4a, 0x63));
    }
    return gradient;
}
// the desktop showing through, behind a "live" sidebar
void ngWallpaperWedge(QPainter &painter, const QRectF &rect, qreal fraction)
{
    QPainterPath wedge;
    wedge.moveTo(rect.topLeft());
    wedge.lineTo(rect.left() + rect.width() * (fraction + 0.08), rect.top());
    wedge.lineTo(rect.left() + rect.width() * (fraction - 0.04), rect.bottom());
    wedge.lineTo(rect.bottomLeft());
    wedge.closeSubpath();
    painter.fillPath(wedge, QColor(0x5d, 0x3f, 0x6e));
}
void ngRim(QPainter &painter, const QRectF &card, qreal radius, const QString &rim, const QPalette &palette)
{
    painter.setBrush(Qt::NoBrush);
    const QRectF line = card.adjusted(0.5, 0.5, -0.5, -0.5);
    if (rim == QLatin1String("soft")) {
        painter.setPen(QPen(ngInk(palette, 0.32), 1));
        painter.drawRoundedRect(line, radius, radius);
    } else if (rim == QLatin1String("diagonal")) {
        QLinearGradient gradient(card.topLeft(), card.bottomRight());
        gradient.setColorAt(0.0, ngInk(palette, 0.85));
        gradient.setColorAt(0.6, ngInk(palette, 0.0));
        painter.setPen(QPen(QBrush(gradient), 1.4));
        painter.drawRoundedRect(line, radius, radius);
    } else if (rim == QLatin1String("bevel")) {
        painter.setPen(QPen(QColor(0, 0, 0, 170), 1));
        painter.drawRoundedRect(line, radius, radius);
        painter.setPen(QPen(ngInk(palette, 0.30), 1));
        painter.drawRoundedRect(line.adjusted(1, 1, -1, -1), radius - 1, radius - 1);
    } else if (rim == QLatin1String("glow")) {
        for (int i = 3; i >= 1; --i) {
            painter.setPen(QPen(ngInk(palette, 0.07 * (4 - i)), i * 2));
            painter.drawRoundedRect(line, radius, radius);
        }
    } else if (rim == QLatin1String("top")) {
        painter.save();
        painter.setClipRect(QRectF(card.left(), card.top(), card.width(), radius + 1));
        painter.setPen(QPen(ngInk(palette, 0.8), 1.4));
        painter.drawRoundedRect(line, radius, radius);
        painter.restore();
    }
}
void ngLetters(QPainter &painter, const QRectF &rect, const QString &text, const QColor &colour, qreal pixelSize, int flags = Qt::AlignCenter)
{
    QFont font = painter.font();
    font.setPixelSize(qMax(6, qRound(pixelSize)));
    font.setWeight(QFont::Bold);
    painter.setFont(font);
    painter.setPen(colour);
    painter.drawText(rect, flags, text);
}
void ngGlyph(QPainter &painter, const QRectF &rect, const QColor &colour, qreal width = 1.6)
{
    painter.setPen(QPen(colour, width));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(rect, rect.width() * 0.22, rect.width() * 0.22);
}

// One row of the miniature list: `background` is card | open | line | stripe | none
// (`washKind` invalid: no colour wash; the mark and the chip keep the colour of the type, `markKind`)
void ngMiniRow(QPainter &painter, const QRectF &row, const QString &background, const QString &mark, const QColor &washKind, bool odd, bool twoLines, bool thumb,
               bool actions, const QPalette &palette, const QColor &markKind = QColor())
{
    const QColor kind = markKind.isValid() ? markKind : washKind;
    painter.setPen(Qt::NoPen);
    if (background == QLatin1String("card")) {
        painter.setBrush(ngInk(palette, 0.06));
        painter.drawRoundedRect(row, 3, 3);
    } else if (background == QLatin1String("stripe") && odd) {
        painter.fillRect(row, ngInk(palette, 0.07));
    }
    if (washKind.isValid() && (background == QLatin1String("card") || background == QLatin1String("open") || background == QLatin1String("line"))) {
        QLinearGradient wash(row.left(), 0, row.left() + row.width() * 0.5, 0);
        wash.setColorAt(0.0, ngWithAlpha(kind, 0.26));
        wash.setColorAt(1.0, ngWithAlpha(kind, 0.0));
        painter.fillRect(row, wash);
    }
    if (background == QLatin1String("line")) {
        painter.fillRect(QRectF(row.left(), row.bottom() - 1, row.width(), 1), ngInk(palette, 0.14));
    }
    const qreal side = qMin(row.height() - 4, 12.0);
    QRectF markRect(row.left() + 5, row.center().y() - side / 2, side, side);
    if (thumb) {
        const QRectF picture = markRect.adjusted(-1, 0, 4, 0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ngPictureBrush(picture));
        painter.drawRoundedRect(picture, 2, 2);
        markRect = picture;
    } else if (mark == QLatin1String("tile")) {
        painter.setPen(QPen(ngWithAlpha(kind, 0.5), 1));
        painter.setBrush(ngWithAlpha(kind, 0.22));
        painter.drawRoundedRect(markRect, 3, 3);
    } else if (mark == QLatin1String("pill")) {
        const QRectF pill(markRect.left(), row.center().y() - side * 0.32, side * 1.3, side * 0.64);
        painter.setPen(QPen(ngWithAlpha(kind, 0.5), 1));
        painter.setBrush(ngWithAlpha(kind, 0.22));
        painter.drawRoundedRect(pill, pill.height() / 2, pill.height() / 2);
        markRect = pill;
    } else if (mark == QLatin1String("header")) {
        const QRectF head(row.left(), row.top(), side + 6, row.height());
        painter.fillRect(head, ngWithAlpha(kind, 0.36));
        markRect = head;
    } else if (mark == QLatin1String("signs")) {
        ngGlyph(painter, markRect.adjusted(1, 1, -1, -1), kind, 1.4);
    } else if (mark == QLatin1String("object") || mark.isEmpty()) {
        const QRectF page(markRect.left(), row.top() + 2, side + 4, row.height() - 2);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(236, 238, 241));
        painter.drawRoundedRect(page, 2, 2);
        ngBar(painter, QRectF(page.left() + 2, page.top() + 2, page.width() * 0.6, 2.5), kind);
        markRect = page;
    } else { // watermark
        painter.setPen(Qt::NoPen);
        painter.setBrush(ngWithAlpha(kind, 0.42));
        painter.drawRoundedRect(markRect.adjusted(0, -1, 5, 1), 2, 2);
    }
    const qreal textLeft = markRect.right() + 6;
    const qreal lineHeight = qMin(4.0, row.height() / 5.0);
    if (twoLines) {
        ngBar(painter, QRectF(textLeft, row.center().y() - lineHeight - 1.5, row.width() * 0.34, lineHeight), ngInk(palette, 0.6));
        ngBar(painter, QRectF(textLeft, row.center().y() + 1.5, row.width() * 0.14, lineHeight + 1), ngWithAlpha(kind, 0.6));
    } else {
        ngBar(painter, QRectF(textLeft, row.center().y() - lineHeight / 2, row.width() * 0.34, lineHeight), ngInk(palette, 0.6));
        ngBar(painter, QRectF(row.left() + row.width() * 0.62, row.center().y() - lineHeight / 2, row.width() * 0.12, lineHeight), ngInk(palette, 0.25));
    }
    if (actions && twoLines) {
        const QRectF pill(row.right() - row.width() * 0.34, row.center().y() - 4, row.width() * 0.16, 8);
        painter.setPen(QPen(ngInk(palette, 0.16), 1));
        painter.setBrush(QColor(0, 0, 0, 80));
        painter.drawRoundedRect(pill, 4, 4);
    }
    ngBar(painter, QRectF(row.right() - row.width() * 0.13, row.center().y() - lineHeight / 2, row.width() * 0.10, lineHeight), ngInk(palette, 0.3));
}

// One card of the miniature: `look` is a | b | c
void ngMiniCard(QPainter &painter, const QRectF &card, const QString &look, const QColor &kind, bool picture, bool typeBackground, const QPalette &palette)
{
    painter.setPen(Qt::NoPen);
    painter.setBrush(ngInk(palette, 0.07));
    painter.drawRoundedRect(card, 5, 5);
    painter.save();
    QPainterPath clip;
    clip.addRoundedRect(card, 5, 5);
    painter.setClipPath(clip);
    QLinearGradient wash(card.topLeft(), look == QLatin1String("a") ? card.bottomLeft() : card.topRight());
    wash.setColorAt(0.0, ngWithAlpha(kind, typeBackground ? 0.36 : 0.22));
    wash.setColorAt(0.7, ngWithAlpha(kind, 0.0));
    painter.fillRect(card, wash);
    const qreal pad = qMax(3.0, card.width() * 0.07);
    const qreal lineHeight = qMax(2.5, card.height() * 0.07);
    if (look == QLatin1String("a")) {
        const QRectF band(card.left(), card.top(), card.width(), card.height() * 0.46);
        if (picture) {
            painter.fillRect(band, ngPictureBrush(band));
        } else if (typeBackground) {
            ngLetters(painter, band.adjusted(0, 0, -pad, 0), QStringLiteral("PDF"), ngWithAlpha(kind, 0.55), band.height() * 0.6, Qt::AlignRight | Qt::AlignVCenter);
        } else {
            const qreal side = band.height() * 0.5;
            ngGlyph(painter, QRectF(band.center().x() - side / 2, band.center().y() - side / 2, side, side), kind);
        }
        ngBar(painter, QRectF(card.left() + pad, band.bottom() + pad, card.width() * 0.6, lineHeight), ngInk(palette, 0.62));
        ngBar(painter, QRectF(card.left() + pad, band.bottom() + pad + lineHeight * 2, card.width() * 0.3, lineHeight), ngWithAlpha(kind, 0.6));
        ngBar(painter, QRectF(card.left() + pad, card.bottom() - pad - lineHeight, card.width() * 0.45, lineHeight), ngInk(palette, 0.22));
    } else if (look == QLatin1String("b")) {
        const qreal side = qMin(card.height() * 0.42, card.width() * 0.24);
        const QRectF icon(card.left() + pad, card.top() + pad, side, side);
        if (picture) {
            painter.setBrush(ngPictureBrush(icon));
            painter.setPen(Qt::NoPen);
            painter.drawRoundedRect(icon, 2, 2);
        } else {
            ngGlyph(painter, icon, kind);
        }
        const qreal x = icon.right() + pad;
        ngBar(painter, QRectF(x, card.top() + pad, card.right() - pad - x, lineHeight), ngInk(palette, 0.62));
        ngBar(painter, QRectF(x, card.top() + pad + lineHeight * 2, (card.right() - pad - x) * 0.5, lineHeight), ngInk(palette, 0.25));
        ngBar(painter, QRectF(x, card.top() + pad + lineHeight * 4, (card.right() - pad - x) * 0.8, lineHeight), ngInk(palette, 0.25));
        ngBar(painter, QRectF(card.left() + pad, card.bottom() - pad - lineHeight * 1.6, side, lineHeight * 1.6), ngWithAlpha(kind, 0.6));
    } else {
        ngGlyph(painter, QRectF(card.left() + pad, card.top() + pad, lineHeight * 2.4, lineHeight * 2.4), kind, 1.2);
        ngBar(painter, QRectF(card.left() + pad + lineHeight * 3.4, card.top() + pad + lineHeight * 0.7, card.width() * 0.45, lineHeight), ngInk(palette, 0.62));
        ngBar(painter, QRectF(card.left() + pad, card.top() + pad + lineHeight * 4, card.width() * 0.24, lineHeight * 1.4), ngWithAlpha(kind, 0.6));
        ngBar(painter, QRectF(card.right() - pad - card.width() * 0.46, card.bottom() - pad - lineHeight * 2.4, card.width() * 0.46, lineHeight * 2.4), ngInk(palette, 0.75));
        ngBar(painter, QRectF(card.left() + pad, card.bottom() - pad - lineHeight, card.width() * 0.26, lineHeight), ngInk(palette, 0.22));
    }
    painter.restore();
}

// The drawing inside a tile: `key` names the option, `id` the choice
void ngDrawChoice(QPainter &painter, const QRectF &rect, const QString &key, const QString &id, const QPalette &palette)
{
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF in = rect.adjusted(6, 6, -6, -6);
    if (key == QLatin1String("preset")) {
        if (id == QLatin1String("glass")) {
            ngWallpaperWedge(painter, rect, 0.34);
        }
        const QRectF panel(in.left(), in.top(), in.width() * 0.26, in.height());
        painter.setPen(id == QLatin1String("glass") ? QPen(ngInk(palette, 0.3), 1) : QPen(Qt::NoPen));
        painter.setBrush(ngBackdropBrush(id == QLatin1String("glass") ? QStringLiteral("live") : QStringLiteral("plain"), panel, palette));
        painter.drawRoundedRect(panel, 4, 4);
        const QRectF main(panel.right() + 6, in.top(), in.right() - panel.right() - 6, in.height());
        static const QColor kinds[4] = {kindDoc, kindPdf, kindSheet, kindCode};
        if (id == QLatin1String("classic")) {
            for (int i = 0; i < 4; ++i) {
                ngMiniRow(painter, QRectF(main.left(), main.top() + i * main.height() / 4, main.width(), main.height() / 4 - 1), QStringLiteral("stripe"), QStringLiteral("signs"),
                          kinds[i], i % 2, false, false, false, palette);
            }
        } else {
            for (int i = 0; i < 4; ++i) {
                const QRectF card(main.left() + (i % 2) * (main.width() / 2 + 2), main.top() + (i / 2) * (main.height() / 2 + 2), main.width() / 2 - 4, main.height() / 2 - 4);
                ngMiniCard(painter, card, QStringLiteral("b"), kinds[i], false, id == QLatin1String("glass"), palette);
            }
        }
    } else if (key == QLatin1String("side")) {
        if (id == QLatin1String("live")) {
            ngWallpaperWedge(painter, rect, 0.42);
        }
        const QRectF panel(in.left(), in.top(), in.width() * 0.36, in.height());
        painter.setPen(id == QLatin1String("plain") ? QPen(Qt::NoPen) : QPen(ngInk(palette, 0.28), 1));
        painter.setBrush(ngBackdropBrush(id, panel, palette));
        painter.drawRoundedRect(panel, 4, 4);
        ngBar(painter, QRectF(panel.right() + 8, in.center().y() - 6, in.width() * 0.4, 4), ngInk(palette, 0.5));
        ngBar(painter, QRectF(panel.right() + 8, in.center().y() + 2, in.width() * 0.24, 4), ngInk(palette, 0.25));
    } else if (key == QLatin1String("rim")) {
        const QRectF card(in.center().x() - 27, in.center().y() - 16, 54, 32);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ngInk(palette, 0.12));
        painter.drawRoundedRect(card, 7, 7);
        ngRim(painter, card, 7, id, palette);
    } else if (key == QLatin1String("rows")) {
        static const QColor kinds[3] = {kindDoc, kindPdf, kindSheet};
        for (int i = 0; i < 3; ++i) {
            ngMiniRow(painter, QRectF(in.left(), in.top() + i * in.height() / 3, in.width(), in.height() / 3 - 2), id, QStringLiteral("signs"), kinds[i], i % 2, false, false,
                      false, palette);
        }
    } else if (key == QLatin1String("mark")) {
        const QColor kind = kindPdf;
        if (id == QLatin1String("tile")) {
            const QRectF tile(in.center().x() - 19, in.center().y() - 19, 38, 38);
            painter.setPen(QPen(ngWithAlpha(kind, 0.5), 1));
            painter.setBrush(ngWithAlpha(kind, 0.2));
            painter.drawRoundedRect(tile, 9, 9);
            ngLetters(painter, tile, QStringLiteral("PDF"), kind, 11);
        } else if (id == QLatin1String("pill")) {
            const QRectF pill(in.center().x() - 26, in.center().y() - 11, 52, 22);
            painter.setPen(QPen(ngWithAlpha(kind, 0.5), 1));
            painter.setBrush(ngWithAlpha(kind, 0.2));
            painter.drawRoundedRect(pill, 11, 11);
            ngLetters(painter, pill, QStringLiteral("PDF"), kind, 11);
        } else if (id == QLatin1String("header")) {
            const QRectF head(rect.left(), rect.top(), 38, rect.height());
            painter.fillRect(head, ngWithAlpha(kind, 0.3));
            ngLetters(painter, head, QStringLiteral("PDF"), kind, 11);
            ngBar(painter, QRectF(head.right() + 8, in.center().y() - 2, in.width() * 0.4, 4), ngInk(palette, 0.5));
        } else if (id == QLatin1String("signs")) {
            ngGlyph(painter, QRectF(in.left() + 6, in.center().y() - 8, 16, 16), kind, 1.8);
            ngLetters(painter, QRectF(in.left() + 28, in.top(), 60, in.height()), QStringLiteral("PDF"), kind, 13, Qt::AlignLeft | Qt::AlignVCenter);
        } else if (id == QLatin1String("object")) {
            // a small page with its type as the title and its size at the foot, as drawn on the cards
            const QRectF page(in.center().x() - 24, in.top() + 4, 48, in.height() + 6);
            painter.save();
            painter.setClipRect(rect);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(236, 238, 241));
            painter.drawRoundedRect(page, 3, 3);
            ngLetters(painter, QRectF(page.left() + 5, page.top() + 2, 40, 16), QStringLiteral("PDF"), kind, 11, Qt::AlignLeft | Qt::AlignVCenter);
            ngBar(painter, QRectF(page.left() + 5, page.top() + 21, 34, 3), QColor(190, 195, 202));
            ngBar(painter, QRectF(page.left() + 5, page.top() + 27, 26, 3), QColor(190, 195, 202));
            painter.restore();
        } else {
            ngLetters(painter, in, QStringLiteral("PDF"), ngWithAlpha(kind, 0.4), in.height() * 0.8, Qt::AlignLeft | Qt::AlignVCenter);
        }
    } else if (key == QLatin1String("sigla")) {
        const QColor kind = kindPdf;
        if (id == QLatin1String("outline")) {
            QFont font = painter.font();
            font.setPixelSize(qRound(in.height() * 0.78));
            font.setWeight(QFont::Black);
            QPainterPath letters;
            letters.addText(QPointF(in.left() + 4, in.bottom() - in.height() * 0.2), font, QStringLiteral("PDF"));
            painter.fillPath(letters, ngWithAlpha(kind, 0.08));
            painter.strokePath(letters, QPen(ngWithAlpha(kind, 0.8), 1.2));
        } else if (id == QLatin1String("label")) {
            ngLetters(painter, in, QStringLiteral("PDF"), kind, 12, Qt::AlignLeft | Qt::AlignVCenter);
        } else {
            ngLetters(painter, in, QStringLiteral("PDF"), ngWithAlpha(kind, 0.4), in.height() * 0.8, Qt::AlignLeft | Qt::AlignVCenter);
        }
    } else if (key == QLatin1String("cards")) {
        const QSizeF size = id == QLatin1String("a") ? QSizeF(52, in.height()) : id == QLatin1String("b") ? QSizeF(96, in.height() * 0.66) : QSizeF(100, in.height() * 0.8);
        ngMiniCard(painter, QRectF(in.center().x() - size.width() / 2, in.center().y() - size.height() / 2, size.width(), size.height()), id, kindImage,
                   id == QLatin1String("a"), false, palette);
    } else if (key == QLatin1String("fit")) {
        const bool stretch = id == QLatin1String("stretch");
        const qreal width = stretch ? (in.width() - 8) / 3 : in.width() * 0.24;
        const qreal step = stretch ? width + 4 : (in.width() - width) / 2;
        for (int i = 0; i < 3; ++i) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(ngInk(palette, 0.16));
            painter.drawRoundedRect(QRectF(in.left() + i * step, in.top() + 4, width, in.height() - 8), 4, 4);
        }
    } else if (key == QLatin1String("cardsmark")) {
        ngMiniCard(painter, QRectF(in.center().x() - 26, in.top(), 52, in.height()), QStringLiteral("a"), kindPdf, false, id == QLatin1String("type"), palette);
    } else if (key == QLatin1String("activity")) {
        painter.fillRect(rect, ngPictureBrush(rect));
        painter.fillRect(rect, QColor(10, 11, 14, 110));
        const qreal k = id == QLatin1String("small") ? 0.8 : id == QLatin1String("large") ? 1.25 : 1.0;
        const qreal h = 16 * k, w = 64 * k;
        const QRectF capsule(rect.center().x() - w / 2, rect.center().y() - h / 2, w, h);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(18, 20, 24, 238));
        painter.drawRoundedRect(capsule, h / 2, h / 2);
        const qreal d = h - 4;
        const QRectF ring(capsule.left() + 2.5, capsule.top() + 2.5, d - 1, d - 1);
        painter.setPen(QPen(QColor(255, 255, 255, 40), 1.6));
        painter.drawEllipse(ring);
        painter.setPen(QPen(palette.color(QPalette::Highlight).lighter(130), 1.6, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(ring, 90 * 16, -150 * 16);
        ngBar(painter, QRectF(capsule.left() + d + 6, capsule.center().y() - 1.5, w * 0.4, 3), QColor(230, 232, 236, 200));
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, 30));
        painter.drawEllipse(QRectF(capsule.right() - d - 2, capsule.top() + 2, d, d));
    } else if (key == QLatin1String("badge")) {
        if (id == QLatin1String("inside")) {
            // a box with its type printed on the side
            painter.fillRect(rect, ngWithAlpha(kindPdf, 0.12));
            const QRectF box(rect.center().x() - 26, rect.top() + 14, 52, rect.height());
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(120, 98, 190));
            painter.drawRoundedRect(box, 3, 3);
            painter.setBrush(QColor(168, 146, 232));
            painter.drawRoundedRect(QRectF(box.left() - 3, box.top() - 4, box.width() + 6, 9), 3, 3);
            QFont f = painter.font();
            f.setPixelSize(12);
            f.setWeight(QFont::Black);
            painter.setFont(f);
            painter.setPen(QColor(232, 226, 250));
            painter.drawText(QRectF(box.left(), box.top() + 8, box.width(), 16), Qt::AlignCenter, QStringLiteral("RPM"));
            return;
        }
        if (id == QLatin1String("band")) {
            // a tile: the picture, a band of frosted glass over its foot with the type in a pill and the size
            const QRectF tile(rect.center().x() - 34, rect.top() + 10, 68, rect.height() - 20);
            QPainterPath shape;
            shape.addRoundedRect(tile, 6, 6);
            painter.save();
            painter.setClipPath(shape, Qt::IntersectClip);
            painter.fillRect(tile, ngPictureBrush(tile));
            const QRectF foot(tile.left(), tile.bottom() - 15, tile.width(), 15);
            QLinearGradient glass(foot.left(), foot.top() - 7, foot.left(), foot.top());
            glass.setColorAt(0.0, QColor(16, 17, 22, 0));
            glass.setColorAt(1.0, QColor(16, 17, 22, 140));
            painter.fillRect(QRectF(foot.left(), foot.top() - 7, foot.width(), 7), glass);
            painter.fillRect(foot, QColor(16, 17, 22, 140));
            painter.restore();
            const qreal hue = kindPdf.hslHueF() < 0 ? 0 : kindPdf.hslHueF();
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor::fromHslF(hue, 0.9, 0.76));
            painter.drawRoundedRect(QRectF(foot.left() + 5, foot.center().y() - 4.5, 22, 9), 4.5, 4.5);
            ngBar(painter, QRectF(foot.left() + 10, foot.center().y() - 1.5, 12, 3), QColor::fromHslF(hue, 1.0, 0.15));
            ngBar(painter, QRectF(foot.right() - 24, foot.center().y() - 1.5, 18, 3), QColor(236, 238, 242, 220));
            return;
        }
        if (id == QLatin1String("fold")) {
            // a picture with its bottom right corner folded over, in glass
            painter.fillRect(rect, ngPictureBrush(rect));
            const QPointF corner = rect.bottomRight(), a(corner.x() - 40, corner.y()), b(corner.x(), corner.y() - 30);
            QPainterPath fold;
            fold.moveTo(corner);
            fold.lineTo(a);
            fold.lineTo(b);
            fold.closeSubpath();
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 60));
            painter.drawPath(fold.translated(-2, -2));
            painter.setBrush(QColor(255, 255, 255, 110));
            painter.drawPath(fold);
            painter.setPen(QPen(QColor(255, 255, 255, 220), 1.2));
            painter.drawLine(a, b);
            return;
        }
        if (id == QLatin1String("row")) {
            // the picture above, the two chips in their own row under it
            const QRectF picture(rect.left(), rect.top(), rect.width(), rect.height() * 0.5);
            painter.fillRect(picture, ngPictureBrush(picture));
            ngBar(painter, QRectF(rect.left() + 8, picture.bottom() + 6, rect.width() * 0.5, 4), ngInk(palette, 0.6));
            painter.setPen(QPen(ngWithAlpha(kindPdf, 0.6), 1));
            painter.setBrush(ngWithAlpha(kindPdf, 0.22));
            painter.drawRoundedRect(QRectF(rect.left() + 8, picture.bottom() + 15, 26, 10), 5, 5);
            painter.setPen(QPen(ngInk(palette, 0.25), 1));
            painter.setBrush(ngInk(palette, 0.08));
            painter.drawRoundedRect(QRectF(rect.left() + 38, picture.bottom() + 15, 32, 10), 5, 5);
            return;
        }
        // a picture with the badge at its bottom right (in the middle for "center")
        painter.fillRect(rect, ngPictureBrush(rect));
        const QRectF pill(id == QLatin1String("center") ? rect.center().x() - 27 : rect.right() - 62, rect.bottom() - 26, 54, 18);
        QPainterPath shape;
        shape.addRoundedRect(pill, 9, 9);
        painter.save();
        painter.setClipPath(shape, Qt::IntersectClip);
        if ((id == QLatin1String("glass") || id == QLatin1String("center"))) {
            painter.fillRect(pill, QColor(255, 255, 255, 70));
        } else {
            painter.fillRect(pill, QColor(14, 15, 18, 240));
            painter.fillRect(QRectF(pill.left(), pill.top(), 26, pill.height()), kindPdf);
        }
        painter.restore();
        if ((id == QLatin1String("glass") || id == QLatin1String("center"))) {
            painter.setPen(QPen(QColor(255, 255, 255, 130), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
            painter.setPen(Qt::NoPen);
            painter.setBrush(kindPdf);
            painter.drawEllipse(QPointF(pill.left() + 9, pill.center().y()), 3, 3);
        }
        ngBar(painter, QRectF(pill.left() + ((id == QLatin1String("glass") || id == QLatin1String("center")) ? 16 : 7), pill.center().y() - 1.5, 12, 3), (id == QLatin1String("glass") || id == QLatin1String("center")) ? QColor(255, 255, 255) : QColor(20, 22, 26));
        ngBar(painter, QRectF(pill.left() + 33, pill.center().y() - 1.5, 14, 3), QColor(255, 255, 255, 220));
    } else if (key == QLatin1String("tabs")) {
        // the three bars of the window (title, location, the one above the files) and the files: the tabs in one of them
        const int at = id == QLatin1String("titlebar") ? 0 : id == QLatin1String("top") ? 1 : 2;
        const qreal band = 13;
        for (int i = 0; i < 3; ++i) {
            const QRectF bar(in.left(), in.top() + i * (band + 3), in.width(), band);
            painter.setPen(Qt::NoPen);
            painter.setBrush(ngInk(palette, 0.08));
            painter.drawRoundedRect(bar, 3, 3);
            if (i == at) {
                ngBar(painter, QRectF(bar.left() + 6, bar.center().y() - 3, 34, 6), ngWithAlpha(palette.color(QPalette::Highlight), 0.95));
                ngBar(painter, QRectF(bar.left() + 44, bar.center().y() - 3, 34, 6), ngInk(palette, 0.28));
            } else if (i == 1) {
                ngBar(painter, QRectF(bar.left() + 6, bar.center().y() - 2, bar.width() * 0.5, 4), ngInk(palette, 0.16));
            }
            if (i == 0) {
                for (int dot = 0; dot < 3; ++dot) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(ngInk(palette, 0.35));
                    painter.drawEllipse(QPointF(bar.right() - 8 - dot * 9, bar.center().y()), 2.2, 2.2);
                }
            }
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(ngInk(palette, 0.04));
        painter.drawRoundedRect(QRectF(in.left(), in.top() + 3 * (band + 3), in.width(), in.bottom() - in.top() - 3 * (band + 3)), 3, 3);
    } else if (key == QLatin1String("recentlook")) {
        if (id == QLatin1String("classic")) {
            static const QColor kinds[3] = {kindDoc, kindImage, kindPdf};
            for (int i = 0; i < 3; ++i) {
                ngMiniRow(painter, QRectF(in.left(), in.top() + i * in.height() / 3, in.width(), in.height() / 3 - 2), QStringLiteral("open"), QStringLiteral("signs"), kinds[i],
                          i % 2, false, false, false, palette);
            }
        } else {
            // a day: its name, and the cards of what happened
            ngBar(painter, QRectF(in.left(), in.top(), in.width() * 0.3, 4), ngInk(palette, 0.45));
            const qreal width = (in.width() - 8) / 3;
            static const QColor kinds[3] = {kindImage, kindPdf, kindSheet};
            for (int i = 0; i < 3; ++i) {
                const QRectF card(in.left() + i * (width + 4), in.top() + 9, width, in.height() - 9);
                painter.setPen(Qt::NoPen);
                painter.setBrush(ngInk(palette, 0.10));
                painter.drawRoundedRect(card, 4, 4);
                ngBar(painter, QRectF(card.left() + 4, card.top() + 5, card.width() * 0.6, 3.5), ngInk(palette, 0.55));
                ngBar(painter, QRectF(card.left() + 4, card.top() + 12, card.width() * 0.36, 3.5), ngWithAlpha(kinds[i], 0.8));
            }
        }
    } else if (key == QLatin1String("quickside")) {
        const QPointF cursor(in.center().x(), in.center().y() + 4);
        const QSizeF size(in.width() * 0.32, in.height() * 0.62);
        const QRectF popup = id == QLatin1String("right") ? QRectF(cursor.x() + 10, cursor.y() - size.height() / 2, size.width(), size.height())
            : id == QLatin1String("auto")                 ? QRectF(cursor.x() - size.width() / 2, in.top(), size.width(), size.height() * 0.6)
                                                           : QRectF(cursor.x() - 10 - size.width(), cursor.y() - size.height() / 2, size.width(), size.height());
        painter.setPen(QPen(ngInk(palette, 0.4), 1));
        painter.setBrush(ngPictureBrush(popup));
        painter.drawRoundedRect(popup, 4, 4);
        QPainterPath arrow;
        arrow.moveTo(cursor);
        arrow.lineTo(cursor + QPointF(0, 11));
        arrow.lineTo(cursor + QPointF(3, 8));
        arrow.lineTo(cursor + QPointF(8, 8));
        arrow.closeSubpath();
        painter.setPen(QPen(QColor(0, 0, 0, 160), 1));
        painter.setBrush(palette.color(QPalette::WindowText));
        painter.drawPath(arrow);
    }
}

// Lays its items out left to right and starts a new line when the width runs out
class NgWrapLayout : public QLayout
{
public:
    explicit NgWrapLayout(QWidget *parent, int spacing)
        : QLayout(parent)
        , m_gap(spacing)
    {
        setContentsMargins(0, 0, 0, 0);
    }
    ~NgWrapLayout() override
    {
        qDeleteAll(m_items);
    }
    void addItem(QLayoutItem *item) override
    {
        m_items.append(item);
    }
    int count() const override
    {
        return m_items.count();
    }
    QLayoutItem *itemAt(int index) const override
    {
        return m_items.value(index);
    }
    QLayoutItem *takeAt(int index) override
    {
        return index >= 0 && index < m_items.count() ? m_items.takeAt(index) : nullptr;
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
        return place(QRect(0, 0, width, 0), false);
    }
    void setGeometry(const QRect &rect) override
    {
        QLayout::setGeometry(rect);
        place(rect, true);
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
        return size;
    }

private:
    int place(const QRect &rect, bool apply) const
    {
        int x = rect.x(), y = rect.y(), lineHeight = 0;
        for (QLayoutItem *item : m_items) {
            if (item->widget() && item->widget()->isHidden()) {
                continue;
            }
            const QSize hint = item->sizeHint();
            if (x > rect.x() && x + hint.width() > rect.right() + 1) {
                x = rect.x();
                y += lineHeight + m_gap;
                lineHeight = 0;
            }
            if (apply) {
                item->setGeometry(QRect(QPoint(x, y), hint));
            }
            x += hint.width() + m_gap;
            lineHeight = qMax(lineHeight, hint.height());
        }
        return y + lineHeight - rect.y();
    }
    QList<QLayoutItem *> m_items;
    int m_gap;
};

// A choice: the drawing, its name and, on the wide tiles, a line of description
class NgTile : public QAbstractButton
{
public:
    NgTile(const QString &key, const QString &id, const QString &name, const QString &description, QWidget *parent)
        : QAbstractButton(parent)
        , m_key(key)
        , m_id(id)
        , m_description(description)
    {
        setText(name);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAttribute(Qt::WA_Hover);
    }
    QString id() const
    {
        return m_id;
    }
    QSize sizeHint() const override
    {
        const QFontMetrics metrics(font());
        const int thumb = m_description.isEmpty() ? 56 : 76;
        // a plain tile has room for a name of two lines; a wide one has its name and two lines of description
        return QSize(m_description.isEmpty() ? 106 : 176, 8 + thumb + 6 + (m_description.isEmpty() ? 2 * metrics.height() : 3 * metrics.height() + 2) + 8);
    }
    QSize minimumSizeHint() const override
    {
        return sizeHint();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(isEnabled() ? 1.0 : 0.45);
        const QPalette &pal = palette();
        // the tile, ringed in the accent when chosen (as the tiles of Breeze NG's settings)
        const QRectF frame = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
        // (The chosen one must be seen at a glance, as in Breeze NG's settings: a ring of three pixels in the accent
        // made bright enough for the ground, a wash of it over the tile, and a tick in the corner, drawn last. A ring
        // of two pixels in the scheme's own highlight was all but lost on a dark glass, 2026-12-15.)
        QColor ring = ngAccent(pal);
        {
            const bool darkGround = pal.color(QPalette::Window).lightnessF() < 0.5;
            const qreal hue = ring.hslHueF() < 0 ? 0.58 : ring.hslHueF();
            ring = QColor::fromHslF(hue, ring.hslSaturationF() < 0.15 ? ring.hslSaturationF() : qMax(0.60, double(ring.hslSaturationF())), darkGround ? 0.70 : 0.46);
        }
        QColor wash = ring;
        wash.setAlphaF(0.20);
        painter.setPen(isChecked() ? QPen(ring, 3) : hasFocus() ? QPen(ngInk(pal, 0.35), 1) : QPen(Qt::NoPen));
        painter.setBrush(isChecked() ? QBrush(wash) : QBrush(ngInk(pal, underMouse() ? 0.07 : 0.04)));
        painter.drawRoundedRect(isChecked() ? frame.adjusted(0.5, 0.5, -0.5, -0.5) : frame, 11, 11);
        const QRectF ngTickAt(frame.right() - 28, frame.top() + 10, 18, 18);

        const QFontMetrics metrics(font());
        const int thumbHeight = m_description.isEmpty() ? 56 : 76;
        const QRectF thumb(8, 8, width() - 16, thumbHeight);
        QPainterPath clip;
        clip.addRoundedRect(thumb, 8, 8);
        painter.save();
        painter.setClipPath(clip);
        painter.fillRect(thumb, ngInk(pal, 0.05));
        painter.fillRect(thumb, QColor(0, 0, 0, pal.color(QPalette::Window).lightness() < 128 ? 50 : 12)); // (the drawings are made for a sheet a little darker)
        ngDrawChoice(painter, thumb, m_key, m_id, pal);
        painter.restore();

        QFont nameFont = font();
        nameFont.setWeight(QFont::DemiBold);
        painter.setFont(nameFont);
        painter.setPen(pal.color(QPalette::WindowText));
        const QRectF nameRect(10, thumb.bottom() + 6, width() - 20, m_description.isEmpty() ? 2 * metrics.height() : metrics.height());
        painter.drawText(nameRect, Qt::AlignLeft | Qt::AlignTop | (m_description.isEmpty() ? Qt::TextWordWrap : Qt::TextSingleLine), ngPlainText(text()));
        if (!m_description.isEmpty()) {
            QFont small = font();
            small.setPointSizeF(small.pointSizeF() * 0.9);
            painter.setFont(small);
            painter.setPen(ngFaint(pal));
            painter.drawText(QRectF(10, nameRect.bottom() + 2, width() - 20, 2 * metrics.height()), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, m_description);
        }
        if (isChecked()) {
            // the tick, over the picture's corner
            painter.setPen(Qt::NoPen);
            painter.setBrush(ring);
            painter.drawEllipse(ngTickAt);
            painter.setPen(QPen(ring.lightnessF() > 0.6 ? QColor(20, 24, 32) : QColor(255, 255, 255), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPainterPath tick;
            tick.moveTo(ngTickAt.left() + 5.0, ngTickAt.center().y() + 0.5);
            tick.lineTo(ngTickAt.left() + 8.0, ngTickAt.bottom() - 5.6);
            tick.lineTo(ngTickAt.right() - 4.8, ngTickAt.top() + 5.8);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(tick);
        }
    }

private:
    QString m_key;
    QString m_id;
    QString m_description;
};

}

// A row of tiles, one of which is the current choice
class NgTileRow : public QWidget
{
public:
    NgTileRow(const QString &key, int columns, QWidget *parent)
        : QWidget(parent)
        , m_key(key)
        , m_columns(columns)
    {
        Q_UNUSED(m_columns)
        m_flow = new NgWrapLayout(this, 8);
        QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
    }
    void add(const QString &id, const QString &name, const QString &description = QString())
    {
        auto *tile = new NgTile(m_key, id, name, description, this);
        m_flow->addWidget(tile);
        m_tiles.append(tile);
        connect(tile, &QAbstractButton::clicked, this, [this, id] {
            setCurrent(id);
            if (picked) {
                picked(id);
            }
        });
    }
    void finish()
    {
    }
    void setCurrent(const QString &id)
    {
        for (NgTile *tile : std::as_const(m_tiles)) {
            tile->setChecked(tile->id() == id);
        }
    }
    std::function<void(const QString &)> picked;

private:
    QString m_key;
    int m_columns;
    NgWrapLayout *m_flow;
    QList<NgTile *> m_tiles;
};

// The miniature of the window: it shows what the choices of the page add up to
class NgSettingsPreview : public QWidget
{
public:
    explicit NgSettingsPreview(QWidget *parent)
        : QWidget(parent)
    {
        setFixedSize(220, 162);
    }
    QString side = QStringLiteral("plain"), rim, rows = QStringLiteral("card"), mark, card = QStringLiteral("a");
    bool wash = true;
    bool filters = true, twoLines = true, classicIcons = false, stretch = false, typeBackground = false, cardsView = false, quickView = false;
    QString quickSide;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QPalette &pal = palette();
        const QRectF window = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(window, 9, 9);
        painter.save();
        painter.setClipPath(clip);
        painter.fillRect(window, pal.color(QPalette::Window).darker(pal.color(QPalette::Window).lightness() < 128 ? 112 : 104));
        if (side == QLatin1String("live")) {
            ngWallpaperWedge(painter, window, 0.26);
        }
        const qreal barHeight = 18;
        painter.fillRect(QRectF(window.left(), window.top(), window.width(), barHeight), ngInk(pal, 0.07));
        for (int i = 0; i < 3; ++i) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(ngInk(pal, 0.3));
            painter.drawEllipse(QPointF(window.left() + 12 + i * 11, window.top() + barHeight / 2), 3, 3);
        }
        // the sidebar card
        const QRectF panel(window.left() + 6, window.top() + barHeight + 6, window.width() * 0.25, window.height() - barHeight - 12);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ngBackdropBrush(side, panel, pal));
        painter.drawRoundedRect(panel, 7, 7);
        if (side != QLatin1String("plain")) {
            ngRim(painter, panel, 7, rim, pal);
        }
        for (int i = 0; i < 5; ++i) {
            ngBar(painter, QRectF(panel.left() + 8, panel.top() + 10 + i * 12, panel.width() * (i % 2 ? 0.45 : 0.62), 5), ngInk(pal, i == 1 ? 0.8 : 0.4));
        }
        if (filters) {
            ngBar(painter, QRectF(panel.left() + 8, panel.bottom() - 34, panel.width() * 0.3, 5), ngInk(pal, 0.22));
            ngBar(painter, QRectF(panel.left() + 8, panel.bottom() - 22, panel.width() * 0.6, 5), ngInk(pal, 0.4));
            ngBar(painter, QRectF(panel.left() + 8, panel.bottom() - 11, panel.width() * 0.48, 5), ngInk(pal, 0.4));
        }
        // the view
        const QRectF main(panel.right() + 8, panel.top(), window.right() - panel.right() - 14, panel.height());
        ngBar(painter, QRectF(main.left(), main.top(), main.width() * 0.5, 9), ngInk(pal, 0.10));
        ngBar(painter, QRectF(main.left() + main.width() * 0.54, main.top(), main.width() * 0.18, 9), ngInk(pal, 0.10));
        const QRectF items(main.left(), main.top() + 15, main.width(), main.height() - 15);
        static const QColor kinds[6] = {kindFolder, kindPdf, kindImage, kindSheet, kindDoc, kindCode};
        if (cardsView) {
            const int columns = 3, rowsCount = 2;
            const qreal cellWidth = (items.width() - (columns - 1) * 5) / columns, cellHeight = (items.height() - (rowsCount - 1) * 5) / rowsCount;
            const qreal cardWidth = stretch ? cellWidth : cellWidth * 0.82;
            for (int i = 0; i < 6; ++i) {
                const QRectF cell(items.left() + (i % columns) * (cellWidth + 5), items.top() + (i / columns) * (cellHeight + 5), cellWidth, cellHeight);
                ngMiniCard(painter, QRectF(cell.center().x() - cardWidth / 2, cell.top(), cardWidth, cell.height()), card, kinds[i], i == 2, typeBackground && i != 2, pal);
            }
        } else {
            const qreal rowHeight = items.height() / 6;
            for (int i = 0; i < 6; ++i) {
                ngMiniRow(painter, QRectF(items.left(), items.top() + i * rowHeight, items.width(), rowHeight - (rows == QLatin1String("card") ? 3 : 0)),
                          twoLines ? rows : QStringLiteral("stripe"), classicIcons ? QStringLiteral("tile") : mark, wash ? kinds[i] : QColor(), i % 2, twoLines,
                          twoLines && i == 2, true, pal, kinds[i]);
            }
        }
        if (quickView) {
            const QPointF cursor(items.center().x(), items.center().y());
            const QSizeF size(items.width() * 0.34, items.height() * 0.46);
            const QRectF popup = quickSide == QLatin1String("right") ? QRectF(cursor.x() + 10, cursor.y() - size.height() / 2, size.width(), size.height())
                : quickSide == QLatin1String("auto")                 ? QRectF(cursor.x() - size.width() / 2, cursor.y() - size.height() - 12, size.width(), size.height())
                                                                      : QRectF(cursor.x() - 10 - size.width(), cursor.y() - size.height() / 2, size.width(), size.height());
            painter.setPen(QPen(QColor(255, 255, 255, 90), 1));
            painter.setBrush(ngPictureBrush(popup));
            painter.drawRoundedRect(popup, 5, 5);
            QPainterPath arrow;
            arrow.moveTo(cursor);
            arrow.lineTo(cursor + QPointF(0, 12));
            arrow.lineTo(cursor + QPointF(3.5, 9));
            arrow.lineTo(cursor + QPointF(9, 9));
            arrow.closeSubpath();
            painter.setPen(QPen(QColor(0, 0, 0, 170), 1));
            painter.setBrush(pal.color(QPalette::WindowText));
            painter.drawPath(arrow);
        }
        painter.restore();
        painter.setPen(QPen(ngInk(pal, 0.14), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(window, 9, 9);
    }
};

// The wheel over a slider, a combo box or a spin box scrolls the page, as it does everywhere else on it: those controls
// took the wheel for themselves and changed their value under the pointer while the user was only scrolling past them
// (reported 2026-12-15). One that has the focus still takes it.
class NgWheelPasses : public QObject
{
public:
    using QObject::QObject;
    static void on(QWidget *page)
    {
        auto *filter = new NgWheelPasses(page);
        const auto children = page->findChildren<QWidget *>();
        for (QWidget *child : children) {
            if (qobject_cast<QAbstractSlider *>(child) || qobject_cast<QComboBox *>(child) || qobject_cast<QAbstractSpinBox *>(child)) {
                if (!child->inherits("QScrollBar")) {
                    child->installEventFilter(filter);
                }
            }
        }
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // (a control that has the focus, clicked or reached with the keyboard, keeps the wheel: the user chose it)
        const auto *control = qobject_cast<const QWidget *>(watched);
        if (event->type() == QEvent::Wheel && !(control && control->hasFocus())) {
            event->ignore(); // (not ours: it goes on to what is under the control, the page)
            return true;
        }
        return false;
    }
};

NgSettingsPage::NgSettingsPage(QWidget *parent)
    : SettingsPageBase(parent)
{
    m_hasRecent = KProtocolInfo::isKnownProtocol(QStringLiteral("ngrecent"));
    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ---- left: the sections of the page, as Breeze NG's settings list their pages, and under them the miniature
    auto *left = new QVBoxLayout();
    left->setContentsMargins(0, 0, 0, 0);
    left->setSpacing(6);
    m_nav = new QListWidget(this);
    m_nav->setFrameShape(QFrame::NoFrame);
    m_nav->setIconSize(QSize(22, 22));
    m_nav->setSpacing(0); // (no gaps between the rows: the style's sliding selection is drawn by the rows it crosses, a gap cut it in two)
    m_nav->setFixedWidth(220);
    m_nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_nav->viewport()->setAutoFillBackground(false); // (a list beside the dialog's own list of pages: no sheet of its own)
    left->addWidget(m_nav);
    left->addSpacing(8);
    m_preview = new NgSettingsPreview(this);
    m_preview->setToolTip(ngTr("A sketch of the window with the choices of the page. Nothing changes until you apply.",
                               "Uno schizzo della finestra con le scelte della pagina. Niente cambia finché non applichi."));
    left->addWidget(m_preview, 0, Qt::AlignHCenter);
    // Breeze NG's own settings (widget style, decoration, Aurora): the user's build or the system-wide one. A button
    // under the list, in sight from every section (and a row of the first one)
    const QString homeBuild = QDir::homePath() + QStringLiteral("/.local/breeze-ng");
    QString breezeSettings = QStandardPaths::findExecutable(QStringLiteral("breezeng-settings"));
    if (breezeSettings.isEmpty()) {
        breezeSettings = QStandardPaths::findExecutable(QStringLiteral("breezeng-settings"), {homeBuild + QStringLiteral("/bin"), QStringLiteral("/opt/ng/breeze-ng/bin")});
    }
    const auto openBreezeSettings = [breezeSettings, homeBuild] {
        QProcess process;
        process.setProgram(breezeSettings);
        if (breezeSettings.startsWith(homeBuild)) {
            // the user's build finds its plugins through QT_PLUGIN_PATH, set only from the next login after installing
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            QStringList paths = env.value(QStringLiteral("QT_PLUGIN_PATH")).split(QLatin1Char(':'), Qt::SkipEmptyParts);
            for (const QString &lib : {QStringLiteral("/lib64/plugins"), QStringLiteral("/lib/plugins")}) {
                if (QFileInfo::exists(homeBuild + lib) && !paths.contains(homeBuild + lib)) {
                    paths.prepend(homeBuild + lib);
                }
            }
            env.insert(QStringLiteral("QT_PLUGIN_PATH"), paths.join(QLatin1Char(':')));
            process.setProcessEnvironment(env);
        }
        process.startDetached();
    };
    if (!breezeSettings.isEmpty()) {
        auto *breezeShortcut = new QPushButton(QIcon::fromTheme(QStringLiteral("preferences-desktop-theme")), ngTr("Breeze NG settings…", "Impostazioni di Breeze NG…"), this);
        breezeShortcut->setToolTip(ngTr("Widget style, window decoration and the Aurora lights", "Stile dei widget, decorazione delle finestre e luci di Aurora"));
        breezeShortcut->setFixedWidth(220);
        connect(breezeShortcut, &QPushButton::clicked, this, openBreezeSettings);
        left->addSpacing(4);
        left->addWidget(breezeShortcut, 0, Qt::AlignHCenter);
    }
    left->addStretch();
    outer->addLayout(left);

    // ---- right: a page for each section, scrolling on its own ------------------------------------------
    m_pages = new QStackedWidget(this);
    outer->addWidget(m_pages, 1);
    QVBoxLayout *page = nullptr; // the page being filled
    QVBoxLayout *sec = nullptr; // the section being filled
    auto addPage = [&](const char *name, const QString &icon, const QString &title, const QString &lead) {
        auto *item = new QListWidgetItem(QIcon::fromTheme(icon), title, m_nav);
        item->setSizeHint(QSize(0, 38));
        item->setData(Qt::UserRole, QString::fromLatin1(name));
        auto *content = new QWidget();
        page = new QVBoxLayout(content);
        page->setContentsMargins(18, 12, 18, 16);
        page->setSpacing(12);
        auto *heading = new QLabel(title, content);
        QFont font = heading->font();
        font.setPointSizeF(font.pointSizeF() * 1.25);
        font.setWeight(QFont::DemiBold);
        heading->setFont(font);
        page->addWidget(heading);
        page->addWidget(new NgFaintLabel(lead, content));
        auto *area = new QScrollArea(m_pages);
        area->setFrameShape(QFrame::NoFrame);
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        // (after setWidget, which makes the page fill its background: on glass the window's own sheet has to show)
        content->setAutoFillBackground(false);
        area->viewport()->setAutoFillBackground(false);
        new NgScrollFade(area); // (the content fades out at an edge it goes on beyond)
        m_pages->addWidget(area);
    };
    auto section = [&](const QString &title, const QString &hint = QString()) {
        auto *sheet = new NgSection(title, hint, page->parentWidget());
        page->addWidget(sheet);
        sec = sheet->body();
        return sheet;
    };
    // a line of faint text on the page, outside the sections
    auto pageNote = [&](const QString &text) {
        auto *label = new NgFaintLabel(text, page->parentWidget());
        page->addWidget(label);
        return label;
    };
    auto row = [&](const QString &label, const QString &description, QWidget *control, const QString &tip = QString(), int place = -1) {
        // (a control too wide to stand beside its name goes under it)
        const NgRow::Place where = place >= 0 ? NgRow::Place(place) : control && control->sizeHint().width() > 330 ? NgRow::Under : NgRow::Beside;
        auto *line = new NgRow(label, description, control, where, sec->parentWidget());
        if (!tip.isEmpty()) {
            line->setToolTip(tip);
        }
        sec->addWidget(line);
        return line;
    };
    auto toggle = [&](const QString &label, const QString &description = QString(), const QString &tip = QString()) {
        auto *control = new NgSwitch(sec->parentWidget());
        row(label, description, control, tip);
        return static_cast<QCheckBox *>(control);
    };
    // a row of tiles that drives a (hidden) combo box: one tile per entry, `names` gives each its name and description
    auto tilesFor = [&](QComboBox *combo, const QString &key, const QString &label, const QString &description, const QList<std::pair<QString, QString>> &names) {
        combo->hide();
        auto *tiles = new NgTileRow(key, names.count(), this);
        for (int i = 0; i < combo->count(); ++i) {
            const auto &name = names.value(i);
            tiles->add(combo->itemData(i).toString(), name.first, name.second);
        }
        tiles->finish();
        NgRow *line = row(label, description, tiles, QString(), NgRow::Across);
        tiles->picked = [combo](const QString &id) {
            combo->setCurrentIndex(qMax(0, combo->findData(id)));
        };
        auto sync = [tiles, combo] {
            tiles->setCurrent(combo->currentData().toString());
        };
        connect(combo, &QComboBox::currentIndexChanged, tiles, sync);
        m_syncs.append(sync);
        m_parts.insert(combo, {line});
        m_proxies.append({combo, tiles});
        return tiles;
    };
    // a segmented choice that drives a (hidden) combo box: for the choices among a few short names
    auto segmentFor = [&](QComboBox *combo, const QString &label, const QString &description, const QStringList &names, const QString &tip = QString()) {
        combo->hide();
        auto *choice = new NgSegment(names, sec->parentWidget());
        NgRow *line = row(label, description, choice, tip);
        // (toggled, not clicked: the arrow keys choose too)
        connect(choice->group(), &QButtonGroup::idToggled, combo, [combo](int id, bool on) {
            if (on) {
                combo->setCurrentIndex(id);
            }
        });
        auto sync = [choice, combo] {
            choice->setCurrentIndex(combo->currentIndex());
        };
        connect(combo, &QComboBox::currentIndexChanged, choice, sync);
        m_syncs.append(sync);
        m_parts.insert(combo, {line});
        m_proxies.append({combo, choice});
        return choice;
    };
    // a slider that says its value
    auto sliderIn = [&](const QString &label, const QString &description, int from, int to, const QString &suffix, const QString &tip = QString()) {
        auto *slider = percentSlider(sec->parentWidget(), from, to);
        slider->setAccessibleName(label);
        auto *value = new NgFaintLabel(QString(), sec->parentWidget());
        value->setWordWrap(false);
        const auto say = [value, suffix](int now) {
            value->setText(QString::number(now) + suffix);
        };
        connect(slider, &QSlider::valueChanged, value, say);
        say(slider->value());
        row(label, description, sliderRow(slider, value, sec->parentWidget()), tip);
        connect(slider, &QSlider::valueChanged, this, &NgSettingsPage::changed);
        return slider;
    };
    const auto hiddenCombo = [this](const QList<QVariant> &values) {
        auto *combo = new QComboBox(this);
        for (const QVariant &value : values) {
            combo->addItem(QString(), value);
        }
        combo->hide();
        return combo;
    };

    // ================= Getting started =================
    addPage("inizio", QStringLiteral("go-home"), ngTr("Getting started", "Per iniziare"),
            ngTr("Three starting points. A look changes only what is listed under its tile: everything else on these pages stays as it is.",
                 "Tre punti di partenza. Un aspetto cambia solo ciò che è elencato sotto la sua tessera: tutto il resto di queste pagine resta com'è."));
    section(ngTr("Start from a look", "Parti da un aspetto"), ngTr("You can adjust anything before applying.", "Puoi ritoccare tutto prima di applicare."));
    {
        auto *box = new QWidget(this);
        auto *boxLayout = new QVBoxLayout(box);
        boxLayout->setContentsMargins(0, 0, 0, 0);
        boxLayout->setSpacing(4);
        auto *presetRow = new NgTileRow(QStringLiteral("preset"), 3, box);
        presetRow->add(QStringLiteral("classic"), ngTr("Classic", "Classico"), ngTr("Close to Dolphin: columns, stripes, icons", "Vicino a Dolphin: colonne, strisce, icone"));
        presetRow->add(QStringLiteral("soft"), QStringLiteral("Soft"), ngTr("Card rows, sidebar without glass", "Righe a scheda, barra senza vetro"));
        presetRow->add(QStringLiteral("glass"), QStringLiteral("Glass"), ngTr("Glass sidebar, type as card background", "Barra di vetro, tipo come sfondo"));
        presetRow->finish();
        presetRow->picked = [this](const QString &id) {
            applyPreset(id);
            Q_EMIT changed();
        };
        boxLayout->addWidget(presetRow);
        // what each look changes, under its tile (the same choices for the three, see applyPreset)
        auto *changesRow = new QHBoxLayout();
        changesRow->setContentsMargins(0, 0, 0, 0);
        changesRow->setSpacing(8);
        const QStringList changes = {
            ngTr("Sidebar: plain, disks as a classic section, no filters\nRows: columns, stripes, classic icons\nIcons view: plain\nCards: type icon",
                 "Barra laterale: normale, dischi come sezione classica, senza filtri\nRighe: colonne, strisce, icone classiche\nVista Icone: normale\nTessere: icona del tipo"),
            ngTr("Sidebar: plain, disks as a classic section, filters\nRows: two lines, cards, type marks\nIcons view: dark tiles\nCards: type icon",
                 "Barra laterale: normale, dischi come sezione classica, filtri\nRighe: due linee, schede, segni del tipo\nVista Icone: tessere scure\nTessere: icona del tipo"),
            ngTr("Sidebar: glass, disks as boxes, filters\nRows: two lines, cards, type marks\nIcons view: dark tiles\nCards: type as background",
                 "Barra laterale: vetro, dischi come riquadri, filtri\nRighe: due linee, schede, segni del tipo\nVista Icone: tessere scure\nTessere: tipo come sfondo"),
        };
        for (const QString &text : changes) {
            QLabel *label = ngNote(text, box);
            label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            label->setFixedWidth(176); // the width of a tile with a description
            label->setContentsMargins(9, 0, 0, 0);
            changesRow->addWidget(label, 0, Qt::AlignTop);
        }
        changesRow->addStretch();
        boxLayout->addLayout(changesRow);
        row(QString(), QString(), box, QString(), NgRow::Across);
    }
    section(ngTr("Default view", "Vista predefinita"));
    m_perFolder = toggle(ngTr("Every folder remembers its own view", "Ogni cartella ricorda la sua vista"),
                         ngTr("Sorting, groups, look of the cards.", "Ordinamento, gruppi, aspetto delle tessere."),
                         ngTr("A folder with a view of its own shows \"This folder's view\" in the bar: a click goes back to the default view.",
                              "Una cartella con una vista sua mostra \"Vista di questa cartella\" nella barra: un clic torna alla vista predefinita."));
    // what a new start shows: Dolphin's own choice ("Show on startup"), here where it is looked for, with the selection
    // apart (it came back with the folders, and looked like a choice just made)
    m_startAt = hiddenCombo({true, false});
    segmentFor(m_startAt, ngTr("At start-up", "All'avvio"), QString(),
               {ngTr("Folders and tabs of last time", "Cartelle e schede dell'ultima volta"), ngTr("The home folder", "La cartella iniziale")});
    m_restoreSelection = toggle(ngTr("…and the files that were selected", "…e anche i file che erano selezionati"));
    section(ngTr("General look", "Aspetto generale"), ngTr("Transparency, lights and colours are set in Breeze NG.", "Trasparenze, luci e colori si regolano in Breeze NG."));
    {
        auto *breezeButton = new QPushButton(ngTr("Open…", "Apri…"), this);
        breezeButton->setEnabled(!breezeSettings.isEmpty());
        row(ngTr("Breeze NG settings", "Impostazioni di Breeze NG"),
            breezeSettings.isEmpty() ? ngTr("Breeze NG is not installed.", "Breeze NG non è installato.")
                                     : ngTr("Widget style, window decoration and the Aurora lights.", "Stile dei widget, decorazione delle finestre e luci di Aurora."),
            breezeButton);
        connect(breezeButton, &QPushButton::clicked, this, openBreezeSettings);
    }
    pageNote(ngTr("Changes take effect as soon as they are applied. A DOLPHIN_NG_… variable set at start-up wins: the matching choice is disabled.",
                  "Le modifiche valgono appena applicate. Una variabile DOLPHIN_NG_… impostata all'avvio ha la precedenza: la scelta corrispondente è disattivata."));
    page->addStretch();

    // ================= Sidebar =================
    addPage("barra", QStringLiteral("view-sidetree"), ngTr("Sidebar", "Barra laterale"),
            ngTr("Backdrop, edge and sections of the panel on the left.", "Sfondo, bordo e sezioni del pannello a sinistra."));
    m_glassPanel = new QCheckBox(this);
    m_glassPanel->hide();
    m_backdrop = hiddenCombo({QString(), QStringLiteral("lava"), QStringLiteral("live")});
    section(ngTr("Backdrop of the panel", "Sfondo del pannello"));
    {
        // four tiles for two values: the plain panel, or a glass one over one of the three backdrops
        m_sideRow = new NgTileRow(QStringLiteral("side"), 4, this);
        m_sideRow->add(QStringLiteral("plain"), ngTr("Plain", "Normale"));
        m_sideRow->add(QStringLiteral("image"), ngTr("Blurred image", "Immagine sfocata"));
        m_sideRow->add(QStringLiteral("lava"), ngTr("Animated gradient", "Gradiente animato"));
        m_sideRow->add(QStringLiteral("live"), ngTr("Real desktop blur", "Blur vero del desktop"));
        m_sideRow->finish();
        row(QString(), QString(), m_sideRow, QString(), NgRow::Across);
        m_sideRow->picked = [this](const QString &id) {
            m_glassPanel->setChecked(id != QLatin1String("plain"));
            if (id != QLatin1String("plain")) {
                m_backdrop->setCurrentIndex(qMax(0, m_backdrop->findData(id == QLatin1String("image") ? QString() : id)));
            }
        };
        auto sync = [this] {
            const QString mode = m_backdrop->currentData().toString();
            m_sideRow->setCurrent(!m_glassPanel->isChecked() ? QStringLiteral("plain") : mode.isEmpty() ? QStringLiteral("image") : mode);
        };
        connect(m_glassPanel, &QCheckBox::toggled, m_sideRow, sync);
        connect(m_backdrop, &QComboBox::currentIndexChanged, m_sideRow, sync);
        m_syncs.append(sync);
    }
    // (for every glass backdrop: it is the tint over the picture and over the gradient, and the glass the text shadow
    // reckons with over the real blur)
    m_glass = sliderIn(ngTr("How much shows", "Quanto si vede"), ngTr("With any glass backdrop.", "Con qualunque sfondo di vetro."), 0, 100, QStringLiteral(" %"),
                       ngTr("How much of what is behind the panel shows through it.", "Quanto di ciò che sta dietro il pannello si vede attraverso."));
    m_liveBlur = sliderIn(ngTr("Blur (whole desktop)", "Sfocatura (tutto il desktop)"),
                          ngTr("The compositor's own: every blurred window changes with it.", "Quella del compositor: cambia per tutte le finestre sfocate."), 1, 15, QString(),
                          ngTr("The blur strength of the compositor (KWin's Blur or Better Blur effect). It is a desktop setting: every blurred window changes with it.",
                               "L'intensità del blur del compositor (effetto Sfocatura di KWin o Better Blur). È un'impostazione del desktop: cambia per tutte le finestre sfocate."));
    m_liveBlur->setPageStep(1);
    m_backdropSection = section(ngTr("Image and gradient", "Immagine e gradiente"), ngTr("What the chosen backdrop is made of.", "Di cosa è fatto lo sfondo scelto."));
    m_image = new KUrlRequester(this);
    m_image->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    m_image->setPlaceholderText(ngTr("Desktop wallpaper", "Sfondo del desktop"));
    m_image->setFixedWidth(290);
    row(ngTr("Image", "Immagine"), ngTr("Empty: the wallpaper of each screen.", "Vuoto: lo sfondo del desktop di ogni schermo."), m_image,
        ngTr("Image shown, blurred, behind the sidebar.", "Immagine mostrata, sfocata, dietro la barra laterale."), NgRow::Beside);
    m_blur = sliderIn(ngTr("Blur of the image", "Sfocatura dell'immagine"), QString(), 0, 100, QStringLiteral(" %"));
    m_motion = toggle(ngTr("The image moves slowly", "L'immagine si muove lentamente"), ngTr("Zoom and pan.", "Zoom e scorrimento."));
    m_lavaStyle = hiddenCombo({QString(), QStringLiteral("blobs")});
    segmentFor(m_lavaStyle, ngTr("Animation", "Animazione"), QString(), {ngTr("Flowing gradient", "Gradiente che scorre"), ngTr("Blobs (lava lamp)", "Macchie (lava lamp)")});
    m_lavaColours = hiddenCombo({QString(), QStringLiteral("wallpaper"), QStringLiteral("custom")});
    segmentFor(m_lavaColours, ngTr("Colours", "Colori"), QString(),
               {ngTr("Teal, amber, indigo", "Petrolio, ambra, indaco"), ngTr("From the wallpaper", "Dallo sfondo"), ngTr("Custom", "Personalizzati")});
    m_lavaColourRow = new QWidget(this);
    auto *colourRow = new QHBoxLayout(m_lavaColourRow);
    colourRow->setContentsMargins(0, 0, 0, 0);
    for (KColorButton *&button : m_lavaColour) {
        button = new KColorButton(m_lavaColourRow);
        colourRow->addWidget(button);
        connect(button, &KColorButton::changed, this, &NgSettingsPage::changed);
    }
    row(ngTr("Custom colours", "Colori personalizzati"), QString(), m_lavaColourRow);
    m_lavaSize = sliderIn(ngTr("Size of the colour areas", "Ampiezza delle zone di colore"), QString(), 10, 100, QStringLiteral(" %"));
    m_lavaSpeed = sliderIn(ngTr("Speed of the motion", "Velocità del movimento"), QString(), 5, 100, QStringLiteral(" %"));

    section(ngTr("Edge of the panel", "Bordo del pannello"), ngTr("The edge is not drawn with Breeze NG Aurora.", "Il bordo è ignorato con Breeze NG Aurora."));
    m_rim = hiddenCombo({QString(), QStringLiteral("diagonal"), QStringLiteral("soft"), QStringLiteral("bevel"), QStringLiteral("glow"), QStringLiteral("top")});
    tilesFor(m_rim, QStringLiteral("rim"), QString(), QString(),
             {{ngTr("None", "Nessuno"), {}}, {ngTr("Diagonal", "Diagonale"), {}}, {ngTr("Thin line", "Linea sottile"), {}}, {ngTr("Bevel", "Smusso"), {}},
              {ngTr("Glow", "Alone"), {}}, {ngTr("Light from above", "Luce dall'alto"), {}}});
    m_panelsFlush = toggle(ngTr("Sidebar and Information panel against the window's edges", "Barra e pannello informazioni attaccati ai bordi"));
    m_sidebarCard = toggle(ngTr("An opaque card in place of the glass", "Scheda opaca al posto del vetro"),
                           ngTr("In place of the real desktop blur; the image and the gradient stay.", "Al posto del blur vero del desktop; l'immagine e il gradiente restano."),
                           ngTr("The panel keeps its rounded card, in the colour of the fields, with nothing showing through (as with Breeze NG Soft).",
                                "Il pannello resta una scheda arrotondata, nel colore dei campi, senza niente che traspare (come con Breeze NG Soft)."));
    section(ngTr("Sections", "Sezioni"),
            ngTr("Drag them into their order: what is above the places stays at the top of the panel, what is below at its foot. The check shows or hides a section.",
                 "Trascinale nel loro ordine: quello che sta sopra le risorse resta in alto nel pannello, quello sotto in fondo. La spunta mostra o nasconde una sezione."));
    m_sectionOrder = new QListWidget(this);
    m_sectionOrder->setDragDropMode(QAbstractItemView::InternalMove);
    m_sectionOrder->setDefaultDropAction(Qt::MoveAction);
    m_sectionOrder->setSelectionMode(QAbstractItemView::SingleSelection);
    m_sectionOrder->setFrameShape(QFrame::NoFrame);
    m_sectionOrder->viewport()->setAutoFillBackground(false);
    m_sectionOrder->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // (as tall as its four rows, see fillSectionOrder)
    row(QString(), QString(), m_sectionOrder, QString(), NgRow::Across)->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); // (as tall as its list, which has a fixed height)
    connect(m_sectionOrder->model(), &QAbstractItemModel::rowsMoved, this, &NgSettingsPage::changed);
    connect(m_sectionOrder, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        // the checks drive the switches the rest of the page knows
        const QString name = item->data(Qt::UserRole).toString();
        const bool on = item->checkState() == Qt::Checked;
        if (name == QLatin1String("pinned")) {
            m_sidebarPinned->setChecked(on);
        } else if (name == QLatin1String("filters")) {
            m_sidebarFilters->setChecked(on);
        }
        Q_EMIT changed();
    });
    m_sectionsFollow = toggle(ngTr("The sections below the places come right after them", "Le sezioni sotto le risorse vengono subito dopo"),
                              ngTr("Off: they are at the foot of the panel.", "Spento: stanno in fondo al pannello."));
    m_sidebarPinned = new QCheckBox(this); // driven by the list above
    m_sidebarFilters = new QCheckBox(this);
    m_sidebarPinned->hide();
    m_sidebarFilters->hide();
    section(ngTr("Disks and partitions", "Dischi e partizioni"));
    m_devices = hiddenCombo({QString(), QStringLiteral("list"), QStringLiteral("hide")});
    segmentFor(m_devices, ngTr("How they are shown", "Come si mostrano"), ngTr("Hidden: the removable ones stay.", "Nascosti: restano i rimovibili."),
               {ngTr("Boxes with their usage", "Riquadri con l'uso"), ngTr("Classic section", "Sezione classica"), ngTr("Hidden", "Nascosti")});
    m_deviceList = new QWidget(this);
    {
        auto *deviceLayout = new QVBoxLayout(m_deviceList);
        deviceLayout->setContentsMargins(0, 0, 0, 0);
        deviceLayout->setSpacing(2);
    }
    row(ngTr("Which ones to show", "Quali mostrare"), ngTr("It holds for the Open/Save window too.", "Vale anche per la finestra Apri/Salva."), m_deviceList, QString(), NgRow::Under);
    page->addStretch();

    // ================= Window and tabs =================
    addPage("finestra", QStringLiteral("window"), ngTr("Window and tabs", "Finestra e schede"),
            ngTr("Where the tabs and the window's buttons are.", "Dove stanno le schede e i pulsanti della finestra."));
    section(ngTr("Tabs", "Schede"));
    m_tabsPlace = hiddenCombo({QStringLiteral("titlebar"), QStringLiteral("top"), QStringLiteral("classic")});
    tilesFor(m_tabsPlace, QStringLiteral("tabs"), QString(), QString(),
             {{ngTr("In the title bar", "Nella barra del titolo"), ngTr("After the sidebar button", "Dopo il pulsante della barra laterale")},
              {ngTr("Above the location bar", "Sopra gli indirizzi"), ngTr("Under the system's title bar", "Sotto la barra del titolo di sistema")},
              {ngTr("Above the files", "Sopra i file"), ngTr("As in Dolphin", "Come in Dolphin")}});
    section(ngTr("Bar", "Barra"), ngTr("For the windows opened from now on.", "Vale per le finestre aperte da ora in poi."));
    m_macButtons = toggle(ngTr("Window buttons on the left", "Pulsanti della finestra a sinistra"),
                          ngTr("As on macOS; with the tabs in the title bar.", "Come su macOS; con le schede nella barra del titolo."));
    m_barNames = toggle(ngTr("Names beside New Folder and Split", "Nomi accanto a Nuova cartella e Dividi"),
                        ngTr("On the right of the sort bar.", "A destra della barra di ordinamento."));
    // the title row's own close, maximise and minimise drawn as the window decoration's theme draws them
    m_themeButtons = hiddenCombo({QString(), QStringLiteral("on"), QStringLiteral("off")});
    segmentFor(m_themeButtons, ngTr("Window buttons in the style of the theme", "Pulsanti della finestra nello stile del tema"),
               ngTr("Automatic: with every decoration but Breeze NG. Never: Dolphin NG's own buttons.",
                    "Automatico: con ogni decorazione tranne Breeze NG. Mai: i pulsanti di Dolphin NG."),
               {ngTrc("when it is shown", "Automatic", "Automatico"), ngTr("Always", "Sempre"), ngTr("Never", "Mai")});
    section(ngTr("Information panel", "Pannello informazioni"));
    m_infoHover = toggle(ngTr("Follows the item under the mouse", "Segue l'elemento sotto il mouse"),
                         ngTr("Also in the panel's context menu. Off: the panel is about the selected item.",
                              "Anche nel menu contestuale del pannello. Spento: il pannello riguarda l'elemento selezionato."));
    m_infoClassic = toggle(ngTr("Dolphin's Information panel", "Pannello informazioni di Dolphin"),
                           ngTr("The classic one in place of the NG one; it then follows the mouse by Dolphin's own setting.",
                                "Quello classico al posto di quello NG; segue allora il mouse secondo l'impostazione di Dolphin."));
    page->addStretch();

    // ================= Rows =================
    addPage("righe", QStringLiteral("view-list-details"), ngTr("Rows", "Righe"),
            ngTr("The list view: the shape of a row, the mark of the file type and what is written in it.",
                 "La vista a elenco: forma della riga, segno del tipo di file e cosa c'è scritto."));
    section(ngTr("Shape", "Forma"));
    m_twoLines = toggle(ngTr("Two-line rows, without columns", "Righe su due linee, senza colonne"));
    m_rows = hiddenCombo({QStringLiteral("card"), QStringLiteral("open"), QStringLiteral("line"), QStringLiteral("stripe"), QStringLiteral("none")});
    tilesFor(m_rows, QStringLiteral("rows"), ngTr("Row background", "Sfondo delle righe"), QString(),
             {{ngTrc("background of the rows", "Cards", "Schede"), {}}, {ngTrc("background of the rows: open, without a frame", "Open", "Aperte"), {}}, {ngTr("Line", "Filo"), {}}, {ngTr("Stripes", "Strisce"), {}}, {ngTr("None", "Nessuno"), {}}});
    m_detailsCompact = toggle(ngTr("Compact rows in the Details view", "Righe compatte nella vista Dettagli"),
                              ngTr("Also in the Columns menu of the bar.", "Anche nel menu Colonne della barra."));
    m_detailsTiles = toggle(ngTr("Details view with tiles and coloured rows", "Dettagli con piastrelle e righe colorate"),
                            ngTr("Also in the Columns menu of the bar.", "Anche nel menu Colonne della barra."));
    m_colGap = sliderIn(ngTr("Room between the columns", "Spazio tra le colonne"), QString(), 0, 60, QStringLiteral(" px"));
    section(ngTr("File type mark", "Segno del tipo di file"));
    m_mark = hiddenCombo({QStringLiteral("object"), QStringLiteral("watermark"), QStringLiteral("tile"), QStringLiteral("pill"), QStringLiteral("signs"), QStringLiteral("header")});
    tilesFor(m_mark, QStringLiteral("mark"), QString(), QString(),
             {{ngTr("Drawing, as on the cards", "Disegno, come le tessere"), {}}, {ngTr("Watermark", "Filigrana"), {}}, {ngTr("Tile", "Tessera"), {}}, {ngTr("Pill", "Pillola"), {}},
              {ngTr("Marks only", "Solo segni"), {}}, {ngTr("Header", "Testata"), {}}});
    m_sigla = hiddenCombo({QStringLiteral("fill"), QStringLiteral("outline"), QStringLiteral("label")});
    tilesFor(m_sigla, QStringLiteral("sigla"), ngTr("Watermark letters", "Sigla della filigrana"), QString(),
             {{ngTr("Filled and faint", "Piena e tenue"), {}}, {ngTr("Outline only", "Solo contorno"), {}}, {ngTr("Small label", "Etichetta piccola"), {}}});
    m_icons = toggle(ngTr("Classic icon instead of the mark", "Icona classica invece del segno"));
    m_rowWash = toggle(ngTr("The colour of the type fades into the row", "Il colore del tipo sfuma nella riga"));
    m_folderTint = toggle(ngTr("Folders take the accent colour", "Le cartelle prendono il colore d'accento"));
    section(ngTr("What each row shows", "Cosa mostra ogni riga"));
    m_ago = toggle(ngTr("Days elapsed, under the date", "Giorni trascorsi, sotto la data"));
    m_rowDates = toggle(ngTr("Created and modified, with the days elapsed", "Creato e modificato, con i giorni trascorsi"));
    m_rowActions = toggle(ngTr("Quick actions on the row under the mouse", "Azioni rapide sulla riga sotto il mouse"));
    m_selectCheck = toggle(ngTr("A round check mark on the selected items", "Segno di spunta tondo sugli elementi selezionati"));
    section(ngTr("Folders", "Cartelle"));
    m_folderContentDate = toggle(ngTr("Sorted by date: by the newest thing inside them", "Ordinate per data secondo l'ultima modifica del contenuto"), QString(),
                                 ngTr("Sorted by date modified, a folder counts as modified when something inside it was (its own date changes only when files are added or removed).\n\n"
                                      "It reuses the walk that measures folder sizes, so it goes only as deep as that (Dolphin's depth limit), on local folders only. "
                                      "Changes made by Dolphin or other KDE applications are taken into account at once; changes made by other programs when the folder is shown again, a few seconds later.",
                                      "Ordinando per data di modifica, una cartella vale come modificata quando lo è qualcosa al suo interno (la sua data cambia solo quando si aggiungono o tolgono file).\n\n"
                                      "Usa lo stesso giro che misura le dimensioni delle cartelle, quindi scende solo fin lì (il limite di profondità di Dolphin), e solo nelle cartelle locali. "
                                      "Le modifiche fatte da Dolphin o da altre applicazioni KDE contano subito; quelle fatte da altri programmi quando la cartella viene mostrata di nuovo, qualche secondo dopo."));
    m_folderSizes = toggle(ngTr("Size: space used by the contents", "Dimensione: spazio occupato dal contenuto"),
                           ngTr("Slower in large folders: every folder you open is measured down to its subfolders, which keeps the disk busy for a while "
                                "(longer on network or slow disks). The window stays usable meanwhile; the sizes appear one by one.",
                                "Più lento nelle cartelle grandi: ogni cartella che apri viene misurata fino alle sottocartelle e il disco resta occupato per un po' "
                                "(di più su dischi di rete o lenti). Intanto la finestra resta utilizzabile; le dimensioni compaiono una alla volta."),
                           ngTr("Measures the contents of folders (Dolphin's setting “Folder size: size of contents”, with its depth limit). Otherwise only the number of items.",
                                "Misura il contenuto delle cartelle (impostazione di Dolphin «Dimensione delle cartelle: dimensione del contenuto», con il suo limite di profondità). Altrimenti solo il numero di elementi."));
    m_groupsFolders = hiddenCombo({QString(), QStringLiteral("first")});
    segmentFor(m_groupsFolders, ngTr("In groups, folders go", "Nei gruppi, le cartelle stanno"), ngTr("Also in the Groups menu of the bar.", "Anche nel menu Gruppi della barra."),
               {ngTr("With the files", "Insieme ai file"), ngTr("First", "Per prime")},
               ngTr("With the files: each folder goes where its own size, date or name puts it.", "Insieme ai file: ogni cartella va dove la mettono la sua dimensione, data o nome."));
    page->addStretch();

    // ================= Cards =================
    addPage("tessere", QStringLiteral("view-list-icons"), ngTrc("page of the settings", "Cards", "Tessere"),
            ngTr("The cards view. \"Tessera\", \"Scheda\" and \"Dossier\" are the three kinds; the rest holds for all of them.",
                 "La vista a tessere. \"Tessera\", \"Scheda\" e \"Dossier\" sono i tre tipi; il resto vale per tutti."));
    section(ngTr("Default kind", "Tipo predefinito"),
            ngTr("For every folder without a look of its own: the Cards button in the bar gives the folder it shows a look of its own.",
                 "Per tutte le cartelle senza un aspetto loro: il pulsante Card nella barra dà alla cartella aperta un aspetto suo."));
    m_cards = hiddenCombo({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")});
    tilesFor(m_cards, QStringLiteral("cards"), QString(), QString(),
             {{QStringLiteral("Tessera"), ngTr("Preview on top, details below", "Anteprima in alto, dettagli sotto")},
              {QStringLiteral("Scheda"), ngTr("Icon on the left, everything in three lines", "Icona a sinistra, tutto in tre righe")},
              {QStringLiteral("Dossier"), ngTr("The days elapsed, large", "I giorni trascorsi in grande")}});
    m_cardsFit = hiddenCombo({QString(), QStringLiteral("stretch")});
    segmentFor(m_cardsFit, ngTr("Grid", "Griglia"), QString(), {ngTr("Fixed size", "Misura fissa"), ngTr("Fill the row", "Riempi la riga")});
    // (it acts on the Icons view only: named so, it read as a setting that did nothing in the others)
    m_tiles = toggle(ngTr("Icons view with dark tiles and rounded previews", "Vista Icone con tessere scure e anteprime arrotondate"));
    section(ngTr("Type and size of the file", "Tipo e dimensione del file"));
    m_cardsBadge = hiddenCombo({QString(), QStringLiteral("glass"), QStringLiteral("row"), QStringLiteral("fold"), QStringLiteral("center"), QStringLiteral("inside"), QStringLiteral("band")});
    tilesFor(m_cardsBadge, QStringLiteral("badge"), QString(), QString(),
             {{ngTr("Solid badge", "Etichetta piena"), {}}, {ngTr("Glass badge", "Etichetta di vetro"), {}}, {ngTr("A row of their own", "Riga separata"), {}},
              {ngTr("Folded corner", "Angolo piegato"), ngTr("In glass; larger for heavier files", "In vetro; più grande per i file pesanti")},
              {ngTr("Pill in the middle", "Pillola centrale"), ngTr("Glass, flat, at the foot of the picture", "Vetro piatto, in basso al centro")},
              {ngTr("In the drawing", "Nel disegno"), ngTr("Written on the box, the page, the folder", "Scritti sulla scatola, sulla pagina, sulla cartella")},
              {ngTr("Glass band (Scheda)", "Fascia di vetro (Scheda)"),
               ngTr("Frosted glass over the foot of the picture, the type in a pill of its colour; the card also tells what the file holds and shows the program that opens it",
                    "Vetro smerigliato sul fondo dell'anteprima, il tipo in una pillola del suo colore; la scheda dice anche cosa contiene il file e mostra il programma che lo apre")}});
    m_cardsMark = hiddenCombo({QString(), QStringLiteral("type")});
    tilesFor(m_cardsMark, QStringLiteral("cardsmark"), ngTr("Type mark", "Segno del tipo"), QString(),
             {{ngTr("Type icon", "Icona del tipo"), {}}, {ngTr("Type as background", "Tipo come sfondo"), {}}});
    m_cardsInfo = hiddenCombo({QString(), QStringLiteral("full")});
    segmentFor(m_cardsInfo, ngTr("Details in the card", "Dettagli nella tessera"), QString(),
               {ngTr("Created and modified", "Creato e modificato"), ngTr("Type and permissions too", "Anche tipo e permessi")});
    section(ngTr("On the card", "Sulla tessera"));
    m_activitySize = hiddenCombo({QStringLiteral("small"), QString(), QStringLiteral("large")});
    tilesFor(m_activitySize, QStringLiteral("activity"), ngTr("Work in progress", "Lavoro in corso"),
             ngTr("The size of the mark of a quick action at work.", "La misura dell'indicatore di un'azione rapida."),
             {{ngTr("Small", "Piccola"), {}}, {ngTr("Medium", "Media"), {}}, {ngTr("Large", "Grande"), {}}});
    m_cardsPeek = toggle(ngTr("Small folders list their first items", "Le cartelle piccole elencano i primi elementi"));
    m_cardsLightbox = toggle(ngTr("The eye on a picture opens the full screen view", "L'occhio su un'immagine apre la vista a tutto schermo"),
                             ngTr("Off: it opens the preview card, as for the other files.", "Spento: apre la scheda di anteprima, come per gli altri file."));
    m_cardsFont = new DolphinFontRequester(this);
    row(ngTr("Font of the cards", "Carattere delle tessere"), ngTr("The system's, or one of your choice.", "Di sistema o uno a scelta."), m_cardsFont, QString(), NgRow::Beside);
    connect(m_cardsFont, &DolphinFontRequester::changed, this, &NgSettingsPage::changed);
    pageNote(ngTr("Switch to the view from the View menu (Cards, Ctrl+4) or with the “Cards” button in the filter bar; zooming changes the size of the cards.",
                  "La vista si attiva dal menu Visualizza (Card, Ctrl+4) o dal pulsante «Card» nella barra dei filtri; lo zoom cambia la misura delle card."));
    page->addStretch();

    // ================= Previews =================
    addPage("anteprime", QStringLiteral("view-preview"), ngTr("Previews", "Anteprime"),
            ngTr("Two different things: the quick view when the mouse passes over a file, and the preview card that opens from the eye.",
                 "Due cose diverse: l'anteprima al volo quando il mouse passa su un file, e la scheda di anteprima che si apre dall'occhio."));
    const auto delayBox = [this](int from, int to, int step, bool atOnce) {
        auto *spin = new QSpinBox(this);
        spin->setRange(from, to);
        spin->setSingleStep(step);
        spin->setSuffix(QStringLiteral(" ms"));
        if (atOnce) {
            spin->setSpecialValueText(ngTr("At once", "Subito"));
        }
        return spin;
    };
    section(ngTr("Quick view", "Anteprima al volo"),
            ngTr("Shown when the pointer rests on the small picture of an image, a GIF, a video or a PDF, on cards and rows.",
                 "Compare fermando il mouse sulla miniatura di immagini, GIF, video e PDF, nelle tessere e nelle righe."));
    m_quickView = toggle(ngTr("On in Dolphin NG", "Attiva in Dolphin NG"));
    m_quickDelay = delayBox(0, 3000, 50, true);
    row(ngTr("Shows after", "Compare dopo"), QString(), m_quickDelay);
    m_quickSide = hiddenCombo({QString(), QStringLiteral("right"), QStringLiteral("auto")});
    NgChoice *quickSideRow = segmentFor(m_quickSide, ngTr("Where it shows", "Dove compare"), QString(),
                                        {ngTr("Left of the cursor", "A sinistra del cursore"), ngTr("Right of the cursor", "A destra del cursore"), ngTr("Next to the card", "Accanto alla tessera")});
    section(ngTr("Preview card (the eye)", "Scheda di anteprima (l'occhio)"));
    m_hoverPreview = toggle(ngTr("Opens when the mouse rests on the eye", "Si apre fermando il mouse sull'occhio"));
    m_hoverDelay = delayBox(100, 5000, 100, false);
    row(ngTr("After", "Dopo"), QString(), m_hoverDelay);
    m_float = toggle(ngTr("Floats above the window", "Galleggia sopra la finestra"), ngTr("It can leave the pane.", "Può uscire dal riquadro."));
    // the open/save window (Dialog NG) has a setting of its own: one may want the quick preview here and not there
    section(ngTr("Open/Save window (Dialog NG)", "Finestra Apri/Salva (Dialog NG)"),
            ngTr("The file window of every application, when Dialog NG is installed. The same options are in the window's View menu.",
                 "La finestra dei file di tutte le applicazioni, se Dialog NG è installato. Le stesse opzioni si trovano nel menu Vista della finestra."));
    m_dialogQuick = toggle(ngTr("Quick view", "Anteprima al volo"));
    m_dialogDelay = delayBox(0, 3000, 50, true);
    row(ngTr("Shows after", "Compare dopo"), QString(), m_dialogDelay);
    m_dialogSize = hiddenCombo({QStringLiteral("small"), QStringLiteral("medium"), QStringLiteral("large")});
    NgChoice *dialogSizeRow = segmentFor(m_dialogSize, ngTr("Size", "Dimensione"), QString(), {ngTr("Small", "Piccola"), ngTr("Medium", "Media"), ngTr("Large", "Grande")});
    m_dialogGlass = toggle(ngTr("Glass sidebar", "Barra laterale di vetro"),
                           ngTr("For the windows opened from now on. With Breeze NG Aurora the whole window is glass already.",
                                "Per le finestre aperte da ora in poi. Con Breeze NG Aurora tutta la finestra è già di vetro."));
    page->addStretch();

    // ================= Recent Files =================
    // everything about "Recent Files" in one place: the look of the list (Dolphin NG's own settings), what the
    // ng-recent component lists and its tray icon (its own files in ~/.config/ng-recent), what the ng-fsevents
    // service records (~/.config/ng-fsevents)
    addPage("recenti", QStringLiteral("document-open-recent"), ngTr("Recent Files", "File recenti"),
            ngTr("One page for everything about \"Recent Files\": the list, what it holds and what the service records.",
                 "Una pagina sola per tutto ciò che riguarda \"File recenti\": l'elenco, cosa contiene e cosa registra il servizio."));
    bool fsEvents = false; // the file change service is installed (the test of ng-recent's tray icon)
    for (const char *dir : {"/etc/systemd/system", "/usr/local/lib/systemd/system", "/usr/lib/systemd/system", "/lib/systemd/system"}) {
        fsEvents = fsEvents || QFileInfo::exists(QLatin1String(dir) + QLatin1String("/ng-fsevents.service"));
    }
    const bool trayIcon = !QStandardPaths::findExecutable(QStringLiteral("ng-recent-status")).isEmpty();
    if (!m_hasRecent) {
        pageNote(ngTr("The ng-recent component is not installed: \"Recent Files\" is the desktop's own list, only what applications opened, and has nothing to set here.",
                      "Il componente ng-recent non è installato: \"File recenti\" è l'elenco del desktop, solo ciò che le applicazioni hanno aperto, e qui non ha niente da regolare."));
    }
    // (the rows are made all the same, for loading and applying; their sections are shown only with the component)
    section(ngTr("Look", "Aspetto"))->setVisible(m_hasRecent);
    m_recentLook = hiddenCombo({QString(), QStringLiteral("classic")});
    tilesFor(m_recentLook, QStringLiteral("recentlook"), QString(), QString(), {{ngTr("Cards by day", "Schede per giorno"), {}}, {ngTr("Plain list", "Elenco normale"), {}}});
    m_recentClosed = toggle(ngTr("Things done in one go are one line until clicked", "Le operazioni di gruppo sono una riga sola finché non le apri"),
                            ngTr("Off: they are open on their first files.", "Spento: sono aperte sui primi file."));
    section(ngTr("What to list", "Cosa elencare"))->setVisible(m_hasRecent);
    m_showOpened = toggle(ngTr("The files that were only opened too", "Anche i file soltanto aperti"),
                          ngTr("Off: only what was created, downloaded, moved or changed. Also in the options of the tray icon.",
                               "Spento: solo ciò che è stato creato, scaricato, spostato o modificato. Anche nelle opzioni dell'icona nel vassoio."));
    m_recentLegacy = toggle(ngTr("Only the files applications opened, as in Dolphin", "Solo i file aperti dalle applicazioni, come in Dolphin"),
                            ngTr("The desktop's own list, in place of what was created, downloaded, moved or made.",
                                 "L'elenco del desktop, al posto di ciò che è stato creato, scaricato, spostato o prodotto."));
    m_recentLocations = toggle(ngTr("Show \"Recent Locations\" in the places", "Mostra \"Posizioni recenti\" tra le risorse"));
    {
        auto *control = new QWidget(this);
        auto *controlLayout = new QHBoxLayout(control);
        controlLayout->setContentsMargins(0, 0, 0, 0);
        m_hiddenOperations = new NgFaintLabel(QString(), control);
        m_hiddenOperations->setWordWrap(false);
        m_showHiddenOperations = new QPushButton(ngTr("Show them again", "Mostra di nuovo"), control);
        controlLayout->addWidget(m_hiddenOperations);
        controlLayout->addWidget(m_showHiddenOperations);
        row(ngTr("Hidden operations", "Operazioni nascoste"),
            ngTr("Those taken off the list with \"Hide this operation\". They come back at once.", "Quelle tolte dall'elenco con \"Nascondi questa operazione\". Tornano subito."),
            control);
        connect(m_showHiddenOperations, &QPushButton::clicked, this, [this] {
            // (the list is made anew when its settings file changes: nothing to tell ng-recent)
            QSettings list(QStringLiteral("ng-recent"), QStringLiteral("list"));
            list.remove(QStringLiteral("HiddenOperations"));
            list.sync();
            updateHiddenOperations();
        });
    }
    section(ngTr("In real time (ng-fsevents)", "In tempo reale (ng-fsevents)"),
            fsEvents ? ngTr("What the file change service records for you: three text files, opened in the editor and read again as soon as they are saved.",
                            "Cosa registra per te il servizio delle modifiche ai file: tre file di testo, aperti nell'editor e riletti appena salvati.")
                     : QString())
        ->setVisible(m_hasRecent && (fsEvents || trayIcon));
    if (fsEvents) {
        const QString folder = QDir::homePath() + QStringLiteral("/.config/ng-fsevents");
        // the same files, made with the same first lines, as the options of ng-recent's tray icon
        const auto listButton = [&](const QString &title, const QString &hint, const QString &name, const QString &firstLines) {
            auto *button = new QPushButton(ngTr("Edit…", "Modifica…"), this);
            row(title, hint, button);
            connect(button, &QPushButton::clicked, this, [folder, name, firstLines] {
                QFile file(folder + QLatin1Char('/') + name);
                if (!file.exists() && QDir().mkpath(folder) && file.open(QIODevice::WriteOnly)) {
                    // (only comments, whatever a translation makes of them: any other line would be an entry the service follows)
                    QStringList lines = firstLines.split(QLatin1Char('\n'));
                    for (QString &line : lines) {
                        if (!line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
                            line.prepend(QLatin1String("# "));
                        }
                    }
                    file.write(lines.join(QLatin1Char('\n')).toUtf8());
                    file.close();
                }
                QDesktopServices::openUrl(QUrl::fromLocalFile(file.fileName()));
            });
        };
        listButton(ngTr("Left out", "Esclusi"),
                   ngTr("One per line: a name with * (\"*.iso\") or a folder (\"KVM/\"). Hidden things and the disks of virtual machines are left out already, for everyone.",
                        "Uno per riga: un nome con * (\"*.iso\") o una cartella (\"KVM/\"). Le cose nascoste e i dischi delle macchine virtuali sono già esclusi, per tutti."),
                   QStringLiteral("exclude"),
                   ngTr("# What the file change service (ng-fsevents) leaves out for you, one entry per line.\n"
                        "#\n"
                        "# Already left out, for every user of this computer, by the system file\n"
                        "#     /etc/ng-fsevents/exclude\n"
                        "# as it comes: hidden folders and hidden files, and the disks of virtual machines.\n"
                        "# There is no need to repeat them here. To have one of them recorded, that file is the\n"
                        "# one to change (as administrator).\n"
                        "#\n"
                        "# Here you add your own:\n"
                        "#   a file name, with * and ?:          *.iso\n"
                        "#   a folder of the home:               KVM/\n"
                        "#   a folder's name, wherever it is:    temp-*/\n",
                        "# Cosa il servizio delle modifiche ai file (ng-fsevents) esclude per te, una voce per riga.\n"
                        "#\n"
                        "# Già esclusi, per tutti gli utenti di questo computer, dal file di sistema\n"
                        "#     /etc/ng-fsevents/exclude\n"
                        "# così come viene installato: cartelle e file nascosti, e i dischi delle macchine virtuali.\n"
                        "# Non serve ripeterli qui. Per farne registrare uno va modificato quel file\n"
                        "# (come amministratore).\n"
                        "#\n"
                        "# Qui aggiungi le tue:\n"
                        "#   un nome di file, con * e ?:         *.iso\n"
                        "#   una cartella della home:            KVM/\n"
                        "#   un nome di cartella, ovunque sia:   temp-*/\n"));
        listButton(ngTr("Only these", "Solo questi"),
                   ngTr("Empty: everything is recorded. With entries (\"*.docx\", \"Documents/\"), only those are.",
                        "Vuoto: viene registrato tutto. Con delle voci (\"*.docx\", \"Documenti/\"), solo quelle."),
                   QStringLiteral("include"),
                   ngTr("# The only things the file change service (ng-fsevents) records, one entry per line.\n"
                        "# While this file has no entries, everything is recorded. What the other file leaves out\n"
                        "# (exclude, beside this one) stays out all the same.\n#\n"
                        "# A file name, with * and ?:        *.docx\n"
                        "# A folder of the home:             Documents/\n"
                        "# With names and folders together, a file must match one of each.\n",
                        "# Le sole cose che il servizio delle modifiche ai file (ng-fsevents) registra, una voce per riga.\n"
                        "# Finché questo file non ha voci, viene registrato tutto. Ciò che l'altro file esclude\n"
                        "# (exclude, accanto a questo) resta comunque fuori.\n#\n"
                        "# Un nome di file, con * e ?:       *.docx\n"
                        "# Una cartella della home:          Documenti/\n"
                        "# Con nomi e cartelle insieme, un file deve corrispondere a uno di ciascuno.\n"));
        listButton(ngTr("Recorded all the same", "Registrati comunque"),
                   ngTr("Folders recorded even though hidden or left out, where programs keep files of yours (\"~/.var/app/*/Downloads/\"). "
                        "Telegram's downloads are there already, for everyone.",
                        "Cartelle registrate anche se nascoste o escluse, dove i programmi tengono file tuoi (\"~/.var/app/*/Downloads/\"). "
                        "I download di Telegram ci sono già, per tutti."),
                   QStringLiteral("always"),
                   ngTr("# Folders the file change service (ng-fsevents) records for you all the same, even though they\n"
                        "# are hidden or left out: places where programs keep files that are your own.\n"
                        "#\n"
                        "# Already recorded, for every user of this computer, by the system file\n"
                        "#     /etc/ng-fsevents/always\n"
                        "# as it comes: Telegram's downloads and the Downloads folder of any Flatpak application.\n"
                        "#\n"
                        "# Here you add your own, one folder a line (of the home, or absolute). A * or ? stands for\n"
                        "# any name within one part of the path:\n"
                        "#   ~/.var/app/com.example.App/data/files/\n"
                        "#   ~/.local/share/*/attachments/\n",
                        "# Cartelle che il servizio delle modifiche ai file (ng-fsevents) registra comunque per te, anche\n"
                        "# se sono nascoste o escluse: posti in cui i programmi tengono file che sono tuoi.\n"
                        "#\n"
                        "# Già registrate, per tutti gli utenti di questo computer, dal file di sistema\n"
                        "#     /etc/ng-fsevents/always\n"
                        "# così come viene installato: i download di Telegram e la cartella Downloads di ogni app Flatpak.\n"
                        "#\n"
                        "# Qui aggiungi le tue, una cartella per riga (della home, o assoluta). Un * o ? vale per\n"
                        "# qualsiasi nome dentro una parte del percorso:\n"
                        "#   ~/.var/app/com.example.App/data/files/\n"
                        "#   ~/.local/share/*/attachments/\n"));
    }
    m_onlyProblems = nullptr;
    if (trayIcon) {
        m_onlyProblems = toggle(ngTr("Icon in the tray only when something is wrong", "Icona nel vassoio solo quando qualcosa non va"),
                                ngTr("The icon reads this when it starts: it holds from the next login (its own Options window changes it at once).",
                                     "L'icona lo legge quando parte: vale dal prossimo accesso (la sua finestra Opzioni lo cambia subito)."));
    }
    page->addStretch();

    // ================= Advanced =================
    addPage("avanzate", QStringLiteral("configure"), ngTr("Advanced", "Avanzate"),
            ngTr("Options that were only environment variables or keys written by hand. They are seldom needed.",
                 "Opzioni che esistevano solo come variabili d'ambiente o chiavi da scrivere a mano. Servono di rado."));
    section(ngTr("Performance", "Prestazioni"), ngTr("Read when Dolphin NG starts: they need a restart.", "Lette all'avvio di Dolphin NG: richiedono un riavvio."));
    m_itemCache = toggle(ngTr("Keep the pictures of the items in memory", "Memoria delle immagini degli elementi"),
                         ngTr("An item that does not change is drawn once and copied. Off: drawn again at every repaint.",
                              "Un elemento che non cambia viene disegnato una volta e copiato. Spento: ridisegnato a ogni aggiornamento."));
    m_liveResize = toggle(ngTr("Light redrawing of the cards while the window is resized", "Ridisegno leggero delle tessere mentre si ridimensiona"));
    section(ngTr("Glass of the sidebar", "Vetro della barra laterale"),
            ngTr("The veil over the glass, with any glass backdrop and not with Breeze NG Aurora.", "Il velo sopra il vetro, con qualunque sfondo di vetro e non con Breeze NG Aurora."));
    m_frost = sliderIn(ngTr("Frost", "Brina"), ngTr("The white veil, on a light colour scheme.", "Il velo bianco, con uno schema di colori chiaro."), 0, 100, QStringLiteral(" %"));
    m_smoke = sliderIn(ngTr("Smoke", "Fumo"), ngTr("The veil of the window's colour, on a dark scheme.", "Il velo del colore della finestra, con uno schema scuro."), 0, 100,
                       QStringLiteral(" %"));
    section(ngTr("Real desktop blur, on X11", "Blur vero del desktop, su X11"),
            ngTr("The darkening of the glass follows what is behind the window, between these two values.",
                 "Lo scurimento del vetro segue ciò che sta dietro la finestra, tra questi due valori."));
    m_glassDark = sliderIn(ngTr("Over a dark backdrop", "Su sfondo scuro"), QString(), 0, 100, QStringLiteral(" %"));
    m_glassLight = sliderIn(ngTr("Over a light backdrop", "Su sfondo chiaro"), QString(), 0, 100, QStringLiteral(" %"));
    page->addStretch();

    m_nav->setFixedHeight(m_nav->count() * 38 + 8); // all the sections, never a scroll bar
    connect(m_nav, &QListWidget::currentRowChanged, this, [this](int index) {
        m_pages->setCurrentIndex(index);
        updatePreview();
    });
    // DOLPHIN_NG_SETTINGS_TAB=0..7 opens the page on that section (screenshots, links from elsewhere)
    showSection(qBound(0, qEnvironmentVariableIntValue("DOLPHIN_NG_SETTINGS_TAB"), m_pages->count() - 1));

    loadSettings();
    for (const auto &sync : std::as_const(m_syncs)) {
        sync(); // a value that loads as the first entry changes nothing, so no signal marked its tile
    }

    // what the environment decides cannot be changed here
    const QList<std::pair<QWidget *, const char *>> bound = {
        {m_glassPanel, "SIDEBAR"},
        {m_sidebarCard, "SIDEBAR"},
        {m_backdrop, "GLASS_MODE"},
        {m_image, "GLASS_IMAGE"},
        {m_glass, "GLASS"},
        {m_blur, "GLASS_BLUR"},
        {m_motion, "GLASS_MOTION"},
        {m_lavaStyle, "LAVA_STYLE"},
        {m_lavaSize, "LAVA_SIZE"},
        {m_lavaColours, "LAVA_COLORS"},
        {m_lavaColourRow, "LAVA_COLORS"},
        {m_lavaSpeed, "LAVA_SPEED"},
        {m_rim, "GLASS_RIM"},
        {m_devices, "DEVICES"},
        {m_panelsFlush, "PANELS_EDGE"},
        {m_sectionsFollow, "SIDEBAR_FOLLOW"},
        {m_sectionOrder, "SIDEBAR_ORDER"},
        {m_sectionOrder, "SIDEBAR_DISKS"},
        {m_sectionOrder, "SIDEBAR_FILTERS"},
        {m_sectionOrder, "SIDEBAR_PINNED"},
        {m_sidebarFilters, "SIDEBAR_FILTERS"},
        {m_sidebarPinned, "SIDEBAR_PINNED"},
        {m_tabsPlace, "TABS"},
        {m_macButtons, "TITLE_BUTTONS"},
        {m_barNames, "BAR_NAMES"},
        {m_themeButtons, "THEME_BUTTONS"},
        {m_infoHover, "INFO_HOVER"},
        {m_infoClassic, "INFO"},
        {m_restoreSelection, "RESTORE_SELECTION"},
        {m_twoLines, "LIST"},
        {m_rows, "ROWS"},
        {m_detailsCompact, "DETAILS_DENSITY"},
        {m_detailsTiles, "DETAILS_LOOK"},
        {m_colGap, "COLGAP"},
        {m_icons, "ICONS"},
        {m_mark, "MARK"},
        {m_sigla, "SIGLA"},
        {m_rowWash, "ROW_WASH"},
        {m_folderTint, "FOLDER_TINT"},
        {m_ago, "DATE_AGO"},
        {m_rowDates, "ROW_DATES"},
        {m_rowActions, "ROW_ACTIONS"},
        {m_selectCheck, "SELECT_CHECK"},
        {m_folderContentDate, "SORT_FOLDERS_BY_CONTENT"},
        {m_groupsFolders, "GROUPS_FOLDERS"},
        {m_tiles, "TILES"},
        {m_cards, "CARDS"},
        {m_cardsFit, "CARDS_FIT"},
        {m_cardsInfo, "CARDS_INFO"},
        {m_cardsMark, "CARDS_MARK"},
        {m_cardsBadge, "CARDS_BADGE"},
        {m_activitySize, "ACTIVITY_SIZE"},
        {m_cardsPeek, "CARDS_PEEK"},
        {m_cardsLightbox, "CARDS_LIGHTBOX"},
        {m_quickView, "CARDS_QUICKVIEW"},
        {m_quickDelay, "CARDS_QUICKVIEW"},
        {m_quickSide, "CARDS_QUICKVIEW_SIDE"},
        {m_hoverPreview, "PREVIEW_HOVER"},
        {m_hoverDelay, "PREVIEW_HOVER"},
        {m_float, "PREVIEW_FLOAT"},
        {m_recentLegacy, "RECENT_LEGACY"},
        {m_recentLocations, "RECENT_LOCATIONS"},
        {m_recentLook, "RECENT_LOOK"},
        {m_recentClosed, "RECENT_GROUPS"},
        {m_itemCache, "ITEM_CACHE"},
        {m_liveResize, "LIVE_RESIZE"},
        {m_glassDark, "GLASS_DARK"},
        {m_glassLight, "GLASS_LIGHT"},
        {m_frost, "FROST"},
        {m_smoke, "SMOKE"},
    };
    for (const auto &[widget, name] : bound) {
        if (ngSettingFromEnvironment(name)) {
            widget->setEnabled(false);
        }
    }
    for (const auto &[model, proxy] : std::as_const(m_proxies)) {
        proxy->setEnabled(model->isEnabled()); // the tiles and the segments follow the value they drive
    }
    m_sideRow->setEnabled(m_glassPanel->isEnabled() && m_backdrop->isEnabled());
    // (the delay and the side of the quick view follow its switch, unless the environment holds them)
    const bool quickDelayFree = !ngSettingFromEnvironment("CARDS_QUICKVIEW"), quickSideFree = !ngSettingFromEnvironment("CARDS_QUICKVIEW_SIDE");
    const auto quickViewToggled = [this, quickSideRow, quickDelayFree, quickSideFree](bool on) {
        m_quickDelay->setEnabled(on && quickDelayFree);
        m_quickSide->setEnabled(on && quickSideFree);
        quickSideRow->setEnabled(on && quickSideFree);
    };
    connect(m_quickView, &QCheckBox::toggled, this, quickViewToggled);
    quickViewToggled(m_quickView->isChecked());
    const auto dialogQuickToggled = [this, dialogSizeRow](bool on) {
        m_dialogDelay->setEnabled(on);
        m_dialogSize->setEnabled(on);
        dialogSizeRow->setEnabled(on);
    };
    connect(m_dialogQuick, &QCheckBox::toggled, this, dialogQuickToggled);
    dialogQuickToggled(m_dialogQuick->isChecked());
    const bool restoreSelectionFree = !ngSettingFromEnvironment("RESTORE_SELECTION");
    connect(m_startAt, &QComboBox::currentIndexChanged, this, [this, restoreSelectionFree] {
        m_restoreSelection->setEnabled(m_startAt->currentData().toBool() && restoreSelectionFree);
    });
    m_restoreSelection->setEnabled(m_startAt->currentData().toBool() && restoreSelectionFree);

    QList<QCheckBox *> boxes = {m_perFolder,      m_restoreSelection, m_glassPanel,  m_sidebarCard,   m_motion,        m_panelsFlush,      m_sectionsFollow,
                                m_sidebarFilters, m_sidebarPinned,    m_macButtons,  m_barNames,      m_infoHover,     m_infoClassic,      m_twoLines,
                                m_detailsCompact, m_detailsTiles,     m_icons,       m_rowWash,       m_folderTint,    m_ago,              m_rowDates,
                                m_rowActions,     m_selectCheck,      m_folderSizes, m_tiles,         m_cardsPeek,     m_cardsLightbox,    m_quickView,
                                m_hoverPreview,   m_float,            m_dialogQuick, m_dialogGlass,   m_recentLegacy,  m_recentLocations,  m_recentClosed,
                                m_showOpened,     m_itemCache,        m_liveResize,  m_folderContentDate};
    if (m_onlyProblems) {
        boxes.append(m_onlyProblems);
    }
    for (QCheckBox *box : std::as_const(boxes)) {
        connect(box, &QCheckBox::toggled, this, &NgSettingsPage::changed);
    }
    for (QComboBox *combo : {m_startAt, m_tabsPlace, m_themeButtons, m_backdrop, m_devices, m_lavaStyle, m_lavaColours, m_rim, m_rows, m_mark, m_sigla, m_groupsFolders,
                             m_cards, m_cardsFit, m_cardsInfo, m_cardsMark, m_cardsBadge, m_activitySize, m_quickSide, m_dialogSize, m_recentLook}) {
        connect(combo, &QComboBox::currentIndexChanged, this, &NgSettingsPage::changed);
    }
    for (QSpinBox *spin : {m_hoverDelay, m_quickDelay, m_dialogDelay}) {
        connect(spin, &QSpinBox::valueChanged, this, &NgSettingsPage::changed);
    }
    connect(m_image, &KUrlRequester::textChanged, this, &NgSettingsPage::changed);

    connect(m_devices, &QComboBox::currentIndexChanged, this, &NgSettingsPage::updateDependencies);
    for (QCheckBox *box : {m_glassPanel, m_motion, m_icons, m_hoverPreview}) {
        connect(box, &QCheckBox::toggled, this, &NgSettingsPage::updateDependencies);
    }
    for (QComboBox *combo : {m_backdrop, m_lavaColours, m_mark}) {
        connect(combo, &QComboBox::currentIndexChanged, this, &NgSettingsPage::updateDependencies);
    }
    connect(this, &NgSettingsPage::changed, this, &NgSettingsPage::updatePreview);
    updateDependencies();
    updatePreview();
    NgWheelPasses::on(this);
}

NgSettingsPage::~NgSettingsPage() = default;

int NgSettingsPage::sectionCount() const
{
    return m_pages->count();
}

void NgSettingsPage::showSection(int index)
{
    if (index >= 0 && index < m_nav->count()) {
        m_nav->setCurrentRow(index);
        m_pages->setCurrentIndex(index);
        updatePreview();
    }
}

QString NgSettingsPage::sectionName(int index) const
{
    const QListWidgetItem *item = m_nav->item(index);
    return item ? item->data(Qt::UserRole).toString() : QString();
}

int NgSettingsPage::sectionHeight(int index) const
{
    const auto *scroll = qobject_cast<QScrollArea *>(m_pages->widget(index));
    if (!scroll || !scroll->widget()) {
        return 0;
    }
    const QWidget *content = scroll->widget();
    const int height = content->heightForWidth(scroll->viewport()->width());
    return height >= 0 ? height : content->sizeHint().height();
}

void NgSettingsPage::scrollSection(int index, qreal fraction)
{
    if (const auto *scroll = qobject_cast<QScrollArea *>(m_pages->widget(index))) {
        QScrollBar *bar = scroll->verticalScrollBar();
        bar->setValue(bar->minimum() + qRound((bar->maximum() - bar->minimum()) * fraction));
    }
}

void NgSettingsPage::updateHiddenOperations()
{
    if (!m_hiddenOperations) {
        return;
    }
    const int count = QSettings(QStringLiteral("ng-recent"), QStringLiteral("list")).value(QStringLiteral("HiddenOperations")).toStringList().size();
    m_hiddenOperations->setText(count == 0 ? ngTrc("no hidden actions", "None", "Nessuna") : QString::number(count));
    m_showHiddenOperations->setEnabled(count > 0);
}

void NgSettingsPage::fillSectionOrder(const QStringList &order, bool pinned, bool filters, bool disks)
{
    const QSignalBlocker blocker(m_sectionOrder);
    m_sectionOrder->clear();
    for (const QString &name : order) {
        auto *item = new QListWidgetItem(m_sectionOrder);
        item->setData(Qt::UserRole, name);
        if (name == QLatin1String("places")) {
            item->setText(ngTr("Places (KDE's places, always shown)", "Risorse (i luoghi di KDE, sempre visibili)"));
            item->setIcon(QIcon::fromTheme(QStringLiteral("folder-root")));
            QFont bold = item->font();
            bold.setBold(true);
            item->setFont(bold);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
            continue;
        }
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled | Qt::ItemIsUserCheckable);
        if (name == QLatin1String("pinned")) {
            item->setText(ngTr("Pinned folders and files", "Cartelle e file fissati"));
            item->setIcon(QIcon::fromTheme(QStringLiteral("pin")));
            item->setCheckState(pinned ? Qt::Checked : Qt::Unchecked);
        } else if (name == QLatin1String("filters")) {
            item->setText(ngTr("Filters, with their counts", "Filtri, con i numeri"));
            item->setIcon(QIcon::fromTheme(QStringLiteral("view-filter")));
            item->setCheckState(filters ? Qt::Checked : Qt::Unchecked);
        } else if (name == QLatin1String("disks")) {
            item->setText(ngTr("Disks, with their usage", "Dischi, con l'uso"));
            item->setIcon(QIcon::fromTheme(QStringLiteral("drive-harddisk")));
            item->setCheckState(disks ? Qt::Checked : Qt::Unchecked);
        }
    }
    m_sectionOrder->setFixedHeight(m_sectionOrder->sizeHintForRow(0) * m_sectionOrder->count() + 2 * m_sectionOrder->frameWidth() + 4);
}

// the disks and partitions the places know, as boxes: unticking one hides it in the sidebar (and in the file dialogs,
// as the places' own "Hide" does)
void NgSettingsPage::fillDevices()
{
    for (const auto &entry : std::as_const(m_deviceBoxes)) {
        delete entry.second;
    }
    m_deviceBoxes.clear();
    KFilePlacesModel *places = DolphinPlacesModelSingleton::instance().placesModel();
    if (!places) {
        return;
    }
    for (int row = 0; row < places->rowCount(); ++row) {
        const QModelIndex index = places->index(row, 0);
        const auto group = places->groupType(index);
        if (group != KFilePlacesModel::DevicesType && group != KFilePlacesModel::RemovableDevicesType) {
            continue;
        }
        const QString udi = places->deviceForIndex(index).udi();
        if (udi.isEmpty()) {
            continue;
        }
        auto *box = new QCheckBox(places->text(index), m_deviceList);
        box->setIcon(places->icon(index));
        box->setChecked(!places->isHidden(index));
        connect(box, &QCheckBox::toggled, this, &NgSettingsPage::changed);
        m_deviceList->layout()->addWidget(box);
        m_deviceBoxes.append({udi, box});
    }
    rowOf(m_deviceList)->setVisible(!m_deviceBoxes.isEmpty());
}

void NgSettingsPage::showOption(QWidget *option, bool shown)
{
    // the whole row: of the tiles or the segments a hidden value drives, or the one the control is in
    if (m_parts.contains(option)) {
        for (QWidget *part : m_parts.value(option)) {
            part->setVisible(shown);
        }
    } else {
        rowOf(option)->setVisible(shown);
    }
}

void NgSettingsPage::updatePreview()
{
    const QString mode = m_backdrop->currentData().toString();
    m_preview->side = !m_glassPanel->isChecked() ? QStringLiteral("plain") : mode.isEmpty() ? QStringLiteral("image") : mode;
    m_preview->rim = m_rim->currentData().toString();
    m_preview->filters = m_sidebarFilters->isChecked();
    m_preview->twoLines = m_twoLines->isChecked();
    m_preview->rows = m_rows->currentData().toString();
    m_preview->mark = m_mark->currentData().toString();
    m_preview->classicIcons = m_icons->isChecked();
    m_preview->wash = m_rowWash->isChecked();
    m_preview->card = m_cards->currentData().toString();
    m_preview->stretch = m_cardsFit->currentIndex() == 1;
    m_preview->typeBackground = m_cardsMark->currentIndex() == 1;
    // the section decides which view the miniature shows: rows on "Rows", cards on "Cards" and "Previews"
    const int section = m_pages->currentIndex();
    m_preview->cardsView = section == 4 || section == 5 || (section != 3 && m_twoLines->isChecked());
    m_preview->quickView = section == 5 && m_quickView->isChecked();
    m_preview->quickSide = m_quickSide->currentData().toString();
    m_preview->update();
}

void NgSettingsPage::updateDependencies()
{
    const bool glass = m_glassPanel->isChecked();
    const QString mode = m_backdrop->currentData().toString();
    const bool picture = glass && mode.isEmpty();
    const bool gradient = glass && mode == QLatin1String("lava");

    m_backdropSection->setVisible(picture || gradient); // (the section of what the image and the gradient are made of)
    showOption(m_image, picture);
    showOption(m_glass, glass); // (the tint over the picture and over the gradient, the glass the live blur's text shadow reckons with)
    showOption(m_blur, picture);
    showOption(m_liveBlur, glass && mode == QLatin1String("live"));
    showOption(m_motion, picture);
    showOption(m_lavaStyle, gradient);
    showOption(m_lavaSize, gradient);
    showOption(m_lavaColours, gradient);
    showOption(m_lavaColourRow, gradient && m_lavaColours->currentIndex() == 2);
    showOption(m_lavaSpeed, gradient || (picture && m_motion->isChecked()));
    showOption(m_rim, glass);
    showOption(m_sidebarCard, glass);
    showOption(m_devices, glass);
    m_deviceList->setEnabled(!glass || m_devices->currentData().toString() != QLatin1String("hide"));

    const bool marks = !m_icons->isChecked();
    showOption(m_mark, marks);
    showOption(m_sigla, marks && m_mark->currentData().toString() == QLatin1String("watermark")); // (the letters are the watermark's)
    showOption(m_hoverDelay, m_hoverPreview->isChecked());
}

void NgSettingsPage::loadSettings()
{
    // values of earlier versions, still read where they are used, are stored as what they mean now
    const auto convert = [](const char *key, const char *was, const QString &now) {
        if (!ngSettingFromEnvironment(key)
            && KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG")).readEntry(key, QString()).toLower() == QLatin1String(was)) {
            setNgSetting(key, now);
        }
    };
    convert("GLASS_RIM", "show", QStringLiteral("diagonal"));
    convert("DEVICES", "show", QStringLiteral("list"));
    m_perFolder->setChecked(!GeneralSettings::globalViewProps());
    m_startAt->setCurrentIndex(GeneralSettings::rememberOpenedTabs() ? 0 : 1);
    m_restoreSelection->setChecked(ngSetting("RESTORE_SELECTION").toLower() == QLatin1String("on"));
    m_barNames->setChecked(ngSetting("BAR_NAMES").toLower() == QLatin1String("on"));
    m_macButtons->setChecked(ngSetting("TITLE_BUTTONS").toLower() == QLatin1String("left"));
    m_restoreSelection->setEnabled(GeneralSettings::rememberOpenedTabs());
    m_glassPanel->setChecked(ngSetting("SIDEBAR").toLower() != QLatin1String("plain"));
    m_sidebarCard->setChecked(ngSetting("SIDEBAR").toLower() == QLatin1String("card"));
    m_themeButtons->setCurrentIndex(qMax(0, m_themeButtons->findData(ngSetting("THEME_BUTTONS").toLower())));
    m_infoHover->setChecked(ngSetting("INFO_HOVER").toLower() == QLatin1String("on"));
    m_infoClassic->setChecked(ngSetting("INFO").toLower() == QLatin1String("classic"));
    m_backdrop->setCurrentIndex(qMax(0, m_backdrop->findData(ngSetting("GLASS_MODE").toLower())));
    m_image->setText(ngSetting("GLASS_IMAGE"));
    m_glass->setValue(qBound(0, ngSettingInt("GLASS", 55), 100));
    m_blur->setValue(qBound(0, ngSettingInt("GLASS_BLUR", 45), 100));
    m_liveBlur->setValue(qBound(1, kwinBlurGroup().readEntry("BlurStrength", 15), 15));
    m_motion->setChecked(ngSetting("GLASS_MOTION").toLower() == QLatin1String("drift"));
    m_lavaStyle->setCurrentIndex(ngSetting("LAVA_STYLE").toLower() == QLatin1String("blobs") ? 1 : 0);
    m_lavaSize->setValue(qBound(10, ngSettingInt("LAVA_SIZE", 55), 100));
    m_lavaSpeed->setValue(qBound(5, ngSettingInt("LAVA_SPEED", 30), 100));
    static const char *const defaults[3] = {"#2f6f8f", "#8a5a2c", "#3c4a78"};
    const QString spec = ngSetting("LAVA_COLORS").trimmed().toLower();
    const QStringList custom = spec.split(QLatin1Char(','), Qt::SkipEmptyParts);
    const bool isCustom = !spec.isEmpty() && spec != QLatin1String("wallpaper");
    for (int i = 0; i < 3; ++i) {
        const QColor colour(isCustom && i < custom.size() ? custom.at(i).trimmed() : QString::fromLatin1(defaults[i]));
        m_lavaColour[i]->setColor(colour.isValid() ? colour : QColor(QString::fromLatin1(defaults[i])));
    }
    m_lavaColours->setCurrentIndex(spec.isEmpty() ? 0 : spec == QLatin1String("wallpaper") ? 1 : 2);
    {
        const QString rim = ngSetting("GLASS_RIM").toLower();
        m_rim->setCurrentIndex(qMax(0, m_rim->findData(rim == QLatin1String("show") ? QStringLiteral("diagonal") : rim)));
    }
    {
        const QString devices = ngSetting("DEVICES").toLower();
        m_devices->setCurrentIndex(devices == QLatin1String("hide") ? 2 : devices.isEmpty() ? 0 : 1); // "show" was the old "list"
        m_tabsPlace->setCurrentIndex(qMax(0, m_tabsPlace->findData(ngSetting("TABS").toLower())));
    }
    fillSectionOrder(ngSidebarOrder(), ngSetting("SIDEBAR_PINNED").toLower() != QLatin1String("hide"),
                     ngSetting("SIDEBAR_FILTERS").toLower() != QLatin1String("hide"), ngSetting("SIDEBAR_DISKS").toLower() != QLatin1String("hide"));
    fillDevices();
    m_sidebarFilters->setChecked(ngSetting("SIDEBAR_FILTERS").toLower() != QLatin1String("hide"));
    m_panelsFlush->setChecked(ngPanelsFlush());
    m_sidebarPinned->setChecked(ngSetting("SIDEBAR_PINNED").toLower() != QLatin1String("hide"));
    m_sectionsFollow->setChecked(ngSetting("SIDEBAR_FOLLOW").toLower() == QLatin1String("list"));
    m_recentLegacy->setChecked(ngSetting("RECENT_LEGACY") == QLatin1String("1"));
    m_recentLocations->setChecked(ngSetting("RECENT_LOCATIONS") == QLatin1String("1"));
    m_recentLook->setCurrentIndex(ngSetting("RECENT_LOOK").toLower() == QLatin1String("classic") ? 1 : 0);
    m_showOpened->setChecked(QSettings(QStringLiteral("ng-recent"), QStringLiteral("list")).value(QStringLiteral("ShowOpened"), false).toBool());
    if (m_onlyProblems) {
        m_onlyProblems->setChecked(QSettings(QStringLiteral("ng-recent"), QStringLiteral("status")).value(QStringLiteral("OnlyProblems"), false).toBool());
    }
    updateHiddenOperations();
    m_recentClosed->setChecked(ngSetting("RECENT_GROUPS").toLower() == QLatin1String("closed"));
    m_folderContentDate->setChecked(ngSetting("SORT_FOLDERS_BY_CONTENT").toLower() != QLatin1String("off"));

    m_twoLines->setChecked(ngSetting("LIST").toLower() != QLatin1String("columns"));
    static const NgRowStyle order[] = {NgRowStyle::Card, NgRowStyle::Open, NgRowStyle::Line, NgRowStyle::Stripe, NgRowStyle::None};
    for (int i = 0; i < 5; ++i) {
        if (order[i] == ngRowStyle()) {
            m_rows->setCurrentIndex(i);
        }
    }
    m_icons->setChecked(ngSetting("ICONS").toLower() == QLatin1String("show"));
    m_mark->setCurrentIndex(qMax(0, m_mark->findData(ngSetting("MARK").toLower())));
    m_sigla->setCurrentIndex(qMax(0, m_sigla->findData(ngSetting("SIGLA", QStringLiteral("fill")).toLower())));
    m_ago->setChecked(ngSetting("DATE_AGO").toLower() != QLatin1String("hide"));
    m_rowDates->setChecked(ngSetting("ROW_DATES").toLower() != QLatin1String("hide"));
    m_rowWash->setChecked(ngSetting("ROW_WASH").toLower() != QLatin1String("hide"));
    m_detailsCompact->setChecked(ngSetting("DETAILS_DENSITY").toLower() == QLatin1String("compact"));
    m_detailsTiles->setChecked(ngSetting("DETAILS_LOOK").toLower() == QLatin1String("tiles"));
    m_colGap->setValue(qBound(0, ngSettingInt("COLGAP", 28), 60));
    m_folderTint->setChecked(ngSetting("FOLDER_TINT").toLower() != QLatin1String("off"));
    m_rowActions->setChecked(ngSetting("ROW_ACTIONS").toLower() != QLatin1String("hide"));
    m_selectCheck->setChecked(ngSetting("SELECT_CHECK").toLower() == QLatin1String("show"));
    m_groupsFolders->setCurrentIndex(ngSetting("GROUPS_FOLDERS").toLower() == QLatin1String("first") ? 1 : 0);
    m_folderSizes->setChecked(ContentDisplaySettings::directorySizeMode() == ContentDisplaySettings::EnumDirectorySizeMode::ContentSize);
    const int hover = ngSettingInt("PREVIEW_HOVER", 0);
    m_hoverPreview->setChecked(hover > 0);
    m_hoverDelay->setValue(hover > 0 ? qBound(100, hover, 5000) : 700);
    m_float->setChecked(ngSetting("PREVIEW_FLOAT") == QLatin1String("1"));
    {
        const KConfigGroup dialog(KSharedConfig::openConfig(QStringLiteral("dialog-ngrc")), QStringLiteral("View"));
        m_dialogQuick->setChecked(dialog.readEntry("QuickPreview", true));
        m_dialogDelay->setValue(qBound(0, dialog.readEntry("QuickDelay", 0), 3000));
        m_dialogSize->setCurrentIndex(qMax(0, m_dialogSize->findData(dialog.readEntry("QuickSize", QStringLiteral("medium")))));
        m_dialogDelay->setEnabled(m_dialogQuick->isChecked());
        m_dialogSize->setEnabled(m_dialogQuick->isChecked());
        const KConfigGroup dialogSidebar(KSharedConfig::openConfig(QStringLiteral("dialog-ngrc")), QStringLiteral("Sidebar"));
        m_dialogGlass->setChecked(dialogSidebar.readEntry("Glass", true));
    }
    m_cardsPeek->setChecked(ngSetting("CARDS_PEEK").toLower() == QLatin1String("show"));
    m_cardsLightbox->setChecked(ngSetting("CARDS_LIGHTBOX").toLower() != QLatin1String("off"));
    {
        const ViewModeSettings cards(DolphinView::CardsView);
        m_cardsFont->setMode(cards.useSystemFont() ? DolphinFontRequester::SystemFont : DolphinFontRequester::CustomFont);
        m_cardsFont->setCustomFont(cards.viewFont());
    }
    m_itemCache->setChecked(ngSetting("ITEM_CACHE").toLower() != QLatin1String("off"));
    m_liveResize->setChecked(ngSetting("LIVE_RESIZE").toLower() != QLatin1String("off"));
    m_glassDark->setValue(qBound(0, ngSettingInt("GLASS_DARK", 90), 100));
    m_glassLight->setValue(qBound(0, ngSettingInt("GLASS_LIGHT", 10), 100));
    m_frost->setValue(qBound(0, ngSettingInt("FROST", 55), 100));
    m_smoke->setValue(qBound(0, ngSettingInt("SMOKE", 45), 100));
    m_tiles->setChecked(ngSetting("TILES").toLower() != QLatin1String("off"));
    m_cards->setCurrentIndex(int(ngCardStyle()));
    m_cardsFit->setCurrentIndex(ngCardsStretch() ? 1 : 0);
    m_cardsInfo->setCurrentIndex(ngSetting("CARDS_INFO").toLower() == QLatin1String("full") ? 1 : 0);
    m_cardsMark->setCurrentIndex(ngSetting("CARDS_MARK").toLower() == QLatin1String("type") ? 1 : 0);
    m_activitySize->setCurrentIndex(qMax(0, m_activitySize->findData(ngSetting("ACTIVITY_SIZE").toLower())));
    m_cardsBadge->setCurrentIndex(qMax(0, m_cardsBadge->findData(ngSetting("CARDS_BADGE").toLower())));
    const QString quick = ngSetting("CARDS_QUICKVIEW").toLower();
    m_quickView->setChecked(quick != QLatin1String("off"));
    m_quickDelay->setValue(qBound(0, quick.toInt(), 3000));
    m_quickSide->setCurrentIndex(qMax(0, m_quickSide->findData(ngSetting("CARDS_QUICKVIEW_SIDE").toLower())));
}

void NgSettingsPage::applySettings()
{
    if (GeneralSettings::globalViewProps() == m_perFolder->isChecked()) {
        GeneralSettings::setGlobalViewProps(!m_perFolder->isChecked());
        GeneralSettings::self()->save();
    }
    if (GeneralSettings::rememberOpenedTabs() != m_startAt->currentData().toBool()) {
        GeneralSettings::setRememberOpenedTabs(m_startAt->currentData().toBool());
        GeneralSettings::self()->save();
    }
    setNgSetting("RESTORE_SELECTION", m_restoreSelection->isChecked() ? QStringLiteral("on") : QString());
    setNgSetting("BAR_NAMES", m_barNames->isChecked() ? QStringLiteral("on") : QString());
    setNgSetting("TITLE_BUTTONS", m_macButtons->isChecked() ? QStringLiteral("left") : QString());
    // (not while the environment decides them: the control then shows the environment's value, which is not a choice
    // made here to be kept)
    const auto put = [](const char *key, const QString &value) {
        if (!ngSettingFromEnvironment(key)) {
            setNgSetting(key, value);
        }
    };
    const auto putNumber = [&put](const char *key, int value, int byDefault) {
        put(key, value == byDefault ? QString() : QString::number(value));
    };
    setNgSetting("SIDEBAR", !m_glassPanel->isChecked() ? QStringLiteral("plain") : m_sidebarCard->isChecked() ? QStringLiteral("card") : QString());
    put("THEME_BUTTONS", m_themeButtons->currentData().toString());
    put("INFO_HOVER", m_infoHover->isChecked() ? QStringLiteral("on") : QString());
    put("INFO", m_infoClassic->isChecked() ? QStringLiteral("classic") : QString());
    put("DETAILS_DENSITY", m_detailsCompact->isChecked() ? QStringLiteral("compact") : QString());
    put("DETAILS_LOOK", m_detailsTiles->isChecked() ? QStringLiteral("tiles") : QString());
    putNumber("COLGAP", m_colGap->value(), 28);
    put("FOLDER_TINT", m_folderTint->isChecked() ? QString() : QStringLiteral("off"));
    put("ROW_ACTIONS", m_rowActions->isChecked() ? QString() : QStringLiteral("hide"));
    put("SELECT_CHECK", m_selectCheck->isChecked() ? QStringLiteral("show") : QString());
    put("GROUPS_FOLDERS", m_groupsFolders->currentData().toString());
    put("CARDS_PEEK", m_cardsPeek->isChecked() ? QStringLiteral("show") : QString());
    put("CARDS_LIGHTBOX", m_cardsLightbox->isChecked() ? QString() : QStringLiteral("off"));
    put("ITEM_CACHE", m_itemCache->isChecked() ? QString() : QStringLiteral("off"));
    put("LIVE_RESIZE", m_liveResize->isChecked() ? QString() : QStringLiteral("off"));
    putNumber("GLASS_DARK", m_glassDark->value(), 90);
    putNumber("GLASS_LIGHT", m_glassLight->value(), 10);
    putNumber("FROST", m_frost->value(), 55);
    putNumber("SMOKE", m_smoke->value(), 45);
    {
        ViewModeSettings cards(DolphinView::CardsView);
        const bool systemFont = m_cardsFont->mode() == DolphinFontRequester::SystemFont;
        if (cards.useSystemFont() != systemFont || (!systemFont && cards.viewFont() != m_cardsFont->currentFont())) {
            cards.setUseSystemFont(systemFont);
            cards.setViewFont(m_cardsFont->currentFont());
            cards.save();
        }
    }
    {
        // ng-recent's own settings: the list is made anew when list.conf changes; its tray icon reads status.conf
        // when it starts
        QSettings list(QStringLiteral("ng-recent"), QStringLiteral("list"));
        if (list.value(QStringLiteral("ShowOpened"), false).toBool() != m_showOpened->isChecked()) {
            list.setValue(QStringLiteral("ShowOpened"), m_showOpened->isChecked());
        }
        QSettings status(QStringLiteral("ng-recent"), QStringLiteral("status"));
        if (m_onlyProblems && status.value(QStringLiteral("OnlyProblems"), false).toBool() != m_onlyProblems->isChecked()) {
            status.setValue(QStringLiteral("OnlyProblems"), m_onlyProblems->isChecked());
        }
    }
    setNgSetting("GLASS_MODE", m_backdrop->currentData().toString());
    setNgSetting("GLASS_IMAGE", m_image->text().trimmed());
    setNgSetting("GLASS", QString::number(m_glass->value()));
    setNgSetting("GLASS_BLUR", QString::number(m_blur->value()));
    if (m_backdrop->currentData().toString() == QLatin1String("live") && kwinBlurGroup().readEntry("BlurStrength", 15) != m_liveBlur->value()) {
        KConfigGroup blur = kwinBlurGroup();
        blur.writeEntry("BlurStrength", m_liveBlur->value());
        blur.sync();
        reloadKWinBlur();
    }
    setNgSetting("GLASS_MOTION", m_motion->isChecked() ? QStringLiteral("drift") : QString());
    setNgSetting("LAVA_STYLE", m_lavaStyle->currentData().toString());
    setNgSetting("LAVA_SIZE", QString::number(m_lavaSize->value()));
    setNgSetting("LAVA_SPEED", QString::number(m_lavaSpeed->value()));
    const int colours = m_lavaColours->currentIndex();
    setNgSetting("LAVA_COLORS",
                 colours == 0   ? QString()
                 : colours == 1 ? QStringLiteral("wallpaper")
                                : QStringLiteral("%1,%2,%3").arg(m_lavaColour[0]->color().name(), m_lavaColour[1]->color().name(), m_lavaColour[2]->color().name()));
    setNgSetting("GLASS_RIM", m_rim->currentData().toString());
    setNgSetting("DEVICES", m_devices->currentData().toString());
    // (DISKS_POS is no longer written: the disks' place is in the sections' order; the sidebar still reads it while
    // no order was ever stored)
    setNgSetting("TABS", m_tabsPlace->currentData().toString());
    setNgSetting("SIDEBAR_FOLLOW", m_sectionsFollow->isChecked() ? QStringLiteral("list") : QString());
    if (!ngSettingFromEnvironment("RECENT_LEGACY")) {
        setNgSetting("RECENT_LEGACY", m_recentLegacy->isChecked() ? QStringLiteral("1") : QString());
    }
    if (!ngSettingFromEnvironment("RECENT_LOCATIONS")) {
        setNgSetting("RECENT_LOCATIONS", m_recentLocations->isChecked() ? QStringLiteral("1") : QString());
    }
    if (!ngSettingFromEnvironment("RECENT_GROUPS")) {
        setNgSetting("RECENT_GROUPS", m_recentClosed->isChecked() ? QStringLiteral("closed") : QString());
    }
    if (!ngSettingFromEnvironment("RECENT_LOOK")) {
        setNgSetting("RECENT_LOOK", m_recentLook->currentData().toString());
    }
    {
        QStringList order;
        bool disks = true;
        for (int row = 0; row < m_sectionOrder->count(); ++row) {
            const QListWidgetItem *item = m_sectionOrder->item(row);
            order.append(item->data(Qt::UserRole).toString());
            if (item->data(Qt::UserRole).toString() == QLatin1String("disks")) {
                disks = item->checkState() == Qt::Checked;
            }
        }
        setNgSetting("SIDEBAR_ORDER", order.join(QLatin1Char(',')));
        setNgSetting("SIDEBAR_DISKS", disks ? QString() : QStringLiteral("hide"));
    }
    if (KFilePlacesModel *places = DolphinPlacesModelSingleton::instance().placesModel()) {
        for (const auto &[udi, box] : std::as_const(m_deviceBoxes)) {
            for (int row = 0; row < places->rowCount(); ++row) {
                const QModelIndex index = places->index(row, 0);
                if (places->deviceForIndex(index).udi() == udi) {
                    if (places->isHidden(index) == box->isChecked()) {
                        places->setPlaceHidden(index, !box->isChecked());
                    }
                    break;
                }
            }
        }
    }
    setNgSetting("SIDEBAR_FILTERS", m_sidebarFilters->isChecked() ? QString() : QStringLiteral("hide"));
    setNgSetting("PANELS_EDGE", m_panelsFlush->isChecked() ? QStringLiteral("flush") : QString());
    setNgSetting("SIDEBAR_PINNED", m_sidebarPinned->isChecked() ? QString() : QStringLiteral("hide"));
    setNgSetting("SORT_FOLDERS_BY_CONTENT", m_folderContentDate->isChecked() ? QString() : QStringLiteral("off"));

    setNgSetting("LIST", m_twoLines->isChecked() ? QString() : QStringLiteral("columns"));
    if (m_rows->isEnabled()) {
        static const NgRowStyle order[] = {NgRowStyle::Card, NgRowStyle::Open, NgRowStyle::Line, NgRowStyle::Stripe, NgRowStyle::None};
        setNgRowStyle(order[qBound(0, m_rows->currentIndex(), 4)]);
    }
    setNgSetting("ICONS", m_icons->isChecked() ? QStringLiteral("show") : QString());
    setNgSetting("MARK", m_mark->currentData().toString());
    setNgSetting("SIGLA", m_sigla->currentData().toString());
    setNgSetting("DATE_AGO", m_ago->isChecked() ? QString() : QStringLiteral("hide"));
    setNgSetting("ROW_DATES", m_rowDates->isChecked() ? QString() : QStringLiteral("hide"));
    setNgSetting("ROW_WASH", m_rowWash->isChecked() ? QString() : QStringLiteral("hide"));
    if (m_folderSizes->isChecked() != (ContentDisplaySettings::directorySizeMode() == ContentDisplaySettings::EnumDirectorySizeMode::ContentSize)) {
        ContentDisplaySettings::setDirectorySizeMode(m_folderSizes->isChecked() ? ContentDisplaySettings::EnumDirectorySizeMode::ContentSize
                                                                                : ContentDisplaySettings::EnumDirectorySizeMode::ContentCount);
        ContentDisplaySettings::self()->save();
    }
    setNgSetting("PREVIEW_FLOAT", m_float->isChecked() ? QStringLiteral("1") : QString());
    {
        KConfigGroup dialog(KSharedConfig::openConfig(QStringLiteral("dialog-ngrc")), QStringLiteral("View"));
        dialog.writeEntry("QuickPreview", m_dialogQuick->isChecked());
        dialog.writeEntry("QuickDelay", m_dialogDelay->value());
        dialog.writeEntry("QuickSize", m_dialogSize->currentData().toString());
        dialog.sync();
        KConfigGroup dialogSidebar(KSharedConfig::openConfig(QStringLiteral("dialog-ngrc")), QStringLiteral("Sidebar"));
        if (dialogSidebar.readEntry("Glass", true) != m_dialogGlass->isChecked()) {
            dialogSidebar.writeEntry("Glass", m_dialogGlass->isChecked());
            dialogSidebar.sync();
        }
    }
    setNgSetting("PREVIEW_HOVER", m_hoverPreview->isChecked() ? QString::number(m_hoverDelay->value()) : QString());
    setNgSetting("TILES", m_tiles->isChecked() ? QString() : QStringLiteral("off"));
    setNgSetting("CARDS", m_cards->currentData().toString());
    setNgSetting("CARDS_FIT", m_cardsFit->currentData().toString());
    setNgSetting("CARDS_INFO", m_cardsInfo->currentData().toString());
    setNgSetting("CARDS_MARK", m_cardsMark->currentData().toString());
    setNgSetting("ACTIVITY_SIZE", m_activitySize->currentData().toString());
    setNgSetting("CARDS_BADGE", m_cardsBadge->currentData().toString());
    setNgSetting("CARDS_QUICKVIEW_SIDE", m_quickSide->currentData().toString());
    setNgSetting("CARDS_QUICKVIEW", !m_quickView->isChecked() ? QStringLiteral("off") : m_quickDelay->value() > 0 ? QString::number(m_quickDelay->value()) : QString());

    ngSettingsInvalidate(); // everything that depends on these re-reads them now
}

void NgSettingsPage::restoreDefaults()
{
    m_perFolder->setChecked(true);
    // the same look as ngDefault() in kitemlistwidget.cpp
    m_glassPanel->setChecked(true);
    m_sidebarCard->setChecked(false);
    m_backdrop->setCurrentIndex(qMax(0, m_backdrop->findData(QStringLiteral("live"))));
    m_image->clear();
    m_glass->setValue(55);
    m_blur->setValue(45);
    m_motion->setChecked(false);
    m_lavaStyle->setCurrentIndex(0);
    m_lavaSize->setValue(55);
    m_lavaSpeed->setValue(30);
    m_lavaColours->setCurrentIndex(0);
    m_rim->setCurrentIndex(qMax(0, m_rim->findData(QStringLiteral("diagonal"))));
    m_devices->setCurrentIndex(0);
    m_tabsPlace->setCurrentIndex(0);
    m_startAt->setCurrentIndex(0);
    m_restoreSelection->setChecked(false);
    m_barNames->setChecked(false);
    m_macButtons->setChecked(false);
    m_themeButtons->setCurrentIndex(0);
    m_infoHover->setChecked(false);
    m_infoClassic->setChecked(false);
    m_sectionsFollow->setChecked(false);
    m_recentLegacy->setChecked(false);
    m_recentLocations->setChecked(false);
    m_recentLook->setCurrentIndex(0);
    m_recentClosed->setChecked(false);
    m_showOpened->setChecked(false);
    if (m_onlyProblems) {
        m_onlyProblems->setChecked(false);
    }
    fillSectionOrder({QStringLiteral("places"), QStringLiteral("pinned"), QStringLiteral("filters"), QStringLiteral("disks")}, true, true, true);
    for (const auto &entry : std::as_const(m_deviceBoxes)) {
        entry.second->setChecked(true);
    }
    m_twoLines->setChecked(true);
    m_rows->setCurrentIndex(0);
    m_detailsCompact->setChecked(false);
    m_detailsTiles->setChecked(false);
    m_colGap->setValue(28);
    m_icons->setChecked(false);
    m_mark->setCurrentIndex(qMax(0, m_mark->findData(QStringLiteral("object"))));
    m_sigla->setCurrentIndex(0);
    m_ago->setChecked(true);
    m_rowDates->setChecked(true);
    m_rowWash->setChecked(true);
    m_folderTint->setChecked(true);
    m_rowActions->setChecked(true);
    m_selectCheck->setChecked(false);
    m_groupsFolders->setCurrentIndex(0);
    m_hoverPreview->setChecked(false);
    m_hoverDelay->setValue(700);
    m_float->setChecked(false);
    m_dialogQuick->setChecked(true);
    m_dialogDelay->setValue(0);
    m_dialogSize->setCurrentIndex(1);
    m_dialogGlass->setChecked(true);
    m_folderSizes->setChecked(false);
    m_tiles->setChecked(true);
    m_sidebarFilters->setChecked(true);
    m_panelsFlush->setChecked(false);
    m_sidebarPinned->setChecked(true);
    m_folderContentDate->setChecked(true);
    m_cards->setCurrentIndex(qMax(0, m_cards->findData(QStringLiteral("b"))));
    m_cardsFit->setCurrentIndex(qMax(0, m_cardsFit->findData(QStringLiteral("stretch"))));
    m_cardsInfo->setCurrentIndex(0);
    m_cardsMark->setCurrentIndex(0);
    m_activitySize->setCurrentIndex(1);
    m_cardsBadge->setCurrentIndex(qMax(0, m_cardsBadge->findData(QStringLiteral("band"))));
    m_cardsPeek->setChecked(false);
    m_cardsLightbox->setChecked(true);
    m_cardsFont->setMode(DolphinFontRequester::SystemFont);
    m_quickView->setChecked(true);
    m_quickDelay->setValue(0);
    m_quickSide->setCurrentIndex(0);
    m_itemCache->setChecked(true);
    m_liveResize->setChecked(true);
    m_glassDark->setValue(90);
    m_glassLight->setValue(10);
    m_frost->setValue(55);
    m_smoke->setValue(45);
}

// A look is a starting point for what is seen, and changes that only: the sidebar (glass or not, how the disks are
// shown, the filters), the rows (two lines or columns, their background, marks or icons), the Icons view's tiles and
// the cards' type mark. The same choices for the three looks, so that one undoes another; everything else on the page
// (the view per folder, the start-up, the previews, the disks ticked, the backdrop chosen for the glass...) stays.
// The tiles of the first section list these.
void NgSettingsPage::applyPreset(const QString &name)
{
    const bool classic = name == QLatin1String("classic"), glass = name == QLatin1String("glass");
    m_glassPanel->setChecked(glass);
    m_devices->setCurrentIndex(glass ? 0 : 1); // NG's boxes with the glass, else the classic section
    m_sidebarFilters->setChecked(!classic);
    m_twoLines->setChecked(!classic);
    m_rows->setCurrentIndex(classic ? 3 : 0); // alternating stripes | cards
    m_icons->setChecked(classic);
    m_tiles->setChecked(!classic);
    m_cardsMark->setCurrentIndex(glass ? 1 : 0); // the type as the background of the cards
    {
        // (the filters' check in the list of sections follows its switch)
        const QSignalBlocker blocker(m_sectionOrder);
        for (int row = 0; row < m_sectionOrder->count(); ++row) {
            QListWidgetItem *item = m_sectionOrder->item(row);
            if (item->data(Qt::UserRole).toString() == QLatin1String("filters")) {
                item->setCheckState(classic ? Qt::Unchecked : Qt::Checked);
            }
        }
    }
    updateDependencies();
}

#include "moc_ngsettingspage.cpp"
