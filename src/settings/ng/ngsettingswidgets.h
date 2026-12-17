/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef NGSETTINGSWIDGETS_H
#define NGSETTINGSWIDGETS_H

// dolphin-ng: what the NG settings pages are made of: sections (a sheet with a title, a hint and rows), rows (the
// name of a setting and what it does on the left, its control on the right), switches and segmented choices.
// They are the ones of Breeze NG's settings (breeze-ng, kstyle/config/breezestyleconfig.cpp), copied: the two
// programs share no library. The names are kept, to carry a change from one to the other.
// Nothing here has a fixed colour: sheets, lines and faint text come from the palette's text colour, so the pages
// read the same on a light scheme, on a dark one and on Breeze NG's glass.

#include "kitemviews/kitemlistwidget.h"

#include <QAbstractButton>
#include <QAbstractScrollArea>
#include <KConfigGroup>
#include <KSharedConfig>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QCheckBox>
#include <QEvent>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QPainter>
#include <QPalette>
#include <QScrollBar>
#include <QSlider>

#include <cmath>

namespace NgSettingsUi
{
//* the text colour, as faint as said: lines, sheets and the shapes of the small pictures
inline QColor ngInk(const QPalette &palette, qreal alpha)
{
    QColor colour = palette.color(QPalette::WindowText);
    colour.setAlphaF(alpha);
    return colour;
}

inline QColor ngAccent(const QPalette &palette)
{
    return palette.color(QPalette::Highlight);
}

inline qreal ngLuminance(const QColor &colour)
{
    const auto channel = [](qreal value) {
        return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(colour.redF()) + 0.7152 * channel(colour.greenF()) + 0.0722 * channel(colour.blueF());
}

inline QColor ngMix(const QColor &under, const QColor &over, qreal amount)
{
    return QColor::fromRgbF(under.redF() + (over.redF() - under.redF()) * amount, under.greenF() + (over.greenF() - under.greenF()) * amount,
                            under.blueF() + (over.blueF() - under.blueF()) * amount);
}

//* The colour of faint text (hints, descriptions): the text colour drawn back towards the sheet it is on, but never
//* past a contrast of 4.5 to 1 with that sheet. (The disabled text colour, which Breeze NG's page uses, is that
//* faint only by the style's leave: on stock Breeze, light, it came out at about 2 to 1.)
inline QColor ngFaint(const QPalette &palette)
{
    const QColor text = palette.color(QPalette::WindowText);
    const QColor sheet = ngMix(palette.color(QPalette::Window), text, 0.045); // (a section's sheet, see NgSection)
    const qreal sheetLuminance = ngLuminance(sheet);
    QColor faint = text;
    for (qreal amount = 0.62; amount <= 1.0; amount += 0.02) {
        faint = ngMix(sheet, text, amount);
        const qreal luminance = ngLuminance(faint);
        const qreal contrast = (qMax(luminance, sheetLuminance) + 0.05) / (qMin(luminance, sheetLuminance) + 0.05);
        if (contrast >= 4.5) {
            break;
        }
    }
    return faint;
}

//* a label in the faint colour, whatever the palette becomes
class NgFaintLabel : public QLabel
{
public:
    explicit NgFaintLabel(const QString &text, QWidget *parent)
        : QLabel(text, parent)
    {
        setWordWrap(true);
        tint();
    }

protected:
    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::PaletteChange && !m_tinting) {
            tint();
        }
    }

private:
    void tint()
    {
        m_tinting = true;
        QPalette own = parentWidget() ? parentWidget()->palette() : palette();
        const QColor faint = ngFaint(own);
        own.setColor(QPalette::Active, QPalette::WindowText, faint);
        own.setColor(QPalette::Inactive, QPalette::WindowText, faint);
        setPalette(own);
        m_tinting = false;
    }
    bool m_tinting = false;
};

inline QLabel *groupTitle(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    QFont font = label->font();
    font.setWeight(QFont::DemiBold);
    label->setFont(font);
    return label;
}

//* a line of small, faint text: what a setting does
inline QLabel *ngNote(const QString &text, QWidget *parent)
{
    auto *label = new NgFaintLabel(text, parent);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() * 0.92);
    label->setFont(font);
    return label;
}

//* a choice among a few: the index of the one chosen
class NgChoice : public QWidget
{
public:
    explicit NgChoice(QWidget *parent)
        : QWidget(parent)
        , m_group(new QButtonGroup(this))
    {
    }
    int currentIndex() const
    {
        return m_group->checkedId();
    }
    void setCurrentIndex(int index)
    {
        if (QAbstractButton *button = m_group->button(index)) {
            button->setChecked(true);
        }
    }
    QButtonGroup *group() const
    {
        return m_group;
    }

protected:
    QButtonGroup *m_group;
};

// What is written on the full accent: white, or a dark ink where the accent is a light one. (Not the palette's text on a
// selection: in Breeze NG Aurora that is made for a pale sheet of the accent, a deep blue, and on the full one, the
// chosen segment of these pages, it was hardly read, 2026-12-16)
inline QColor ngOnAccent(const QPalette &palette)
{
    const QColor accent = ngAccent(palette);
    const qreal light = 0.2126 * accent.redF() * accent.redF() + 0.7152 * accent.greenF() * accent.greenF() + 0.0722 * accent.blueF() * accent.blueF();
    return light > 0.50 ? QColor(20, 28, 42) : QColor(255, 255, 255);
}

//* one choice of a segmented control
class NgSegmentButton : public QAbstractButton
{
public:
    NgSegmentButton(const QString &text, QWidget *parent)
        : QAbstractButton(parent)
    {
        setText(text);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    }
    QSize sizeHint() const override
    {
        QFont bold = font();
        bold.setWeight(QFont::DemiBold);
        const QFontMetrics metrics(bold);
        return {metrics.horizontalAdvance(plainText()) + 22, metrics.height() + 11};
    }
    QSize minimumSizeHint() const override
    {
        return sizeHint();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (!isEnabled()) {
            p.setOpacity(0.45);
        }
        const QPalette pal = palette();
        const QRectF area = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (isChecked() || underMouse() || hasFocus()) {
            p.setPen(hasFocus() && !isChecked() ? QPen(ngInk(pal, 0.35), 1) : QPen(Qt::NoPen));
            p.setBrush(isChecked() ? QBrush(ngAccent(pal)) : underMouse() ? QBrush(ngInk(pal, 0.08)) : QBrush(Qt::NoBrush));
            p.drawRoundedRect(area, 7, 7);
        }
        QFont face = font();
        face.setWeight(isChecked() ? QFont::DemiBold : QFont::Normal);
        p.setFont(face);
        p.setPen(isChecked() ? ngOnAccent(pal) : pal.color(QPalette::WindowText));
        p.drawText(rect(), Qt::AlignCenter, plainText());
    }
    void enterEvent(QEnterEvent *) override
    {
        update();
    }
    void leaveEvent(QEvent *) override
    {
        update();
    }

private:
    // (KDE gives every button a keyboard accelerator by putting "&" in its text; these draw their own)
    QString plainText() const
    {
        return text().remove(QLatin1Char('&'));
    }
};

//* a few choices side by side, one of them chosen
class NgSegment : public NgChoice
{
public:
    NgSegment(const QStringList &options, QWidget *parent)
        : NgChoice(parent)
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(3, 3, 3, 3);
        layout->setSpacing(2);
        for (int i = 0; i < options.count(); ++i) {
            auto *button = new NgSegmentButton(options.at(i), this);
            m_group->addButton(button, i);
            layout->addWidget(button);
        }
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(ngInk(palette(), isEnabled() ? 0.07 : 0.04));
        p.drawRoundedRect(rect(), 9, 9);
    }
};

//* on or off, as a switch (a check box in everything but its look)
class NgSwitch : public QCheckBox
{
public:
    explicit NgSwitch(QWidget *parent)
        : QCheckBox(parent)
    {
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    QSize sizeHint() const override
    {
        return {46, 26};
    }
    QSize minimumSizeHint() const override
    {
        return sizeHint();
    }

protected:
    bool hitButton(const QPoint &position) const override
    {
        return rect().contains(position);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (!isEnabled()) {
            p.setOpacity(0.45);
        }
        // (Breeze NG's small controls, its setting SliderStyle: the same switch, at the same end of its row)
        if (ngAurora() && KSharedConfig::openConfig(QStringLiteral("breezengrc"))->group(QStringLiteral("Style")).readEntry("SliderStyle", 0) == 1) {
            p.translate(44, 13);
            p.scale(30.0 / 44.0, 30.0 / 44.0);
            p.translate(-44, -13);
        }
        const QRectF track(2, 2, 42, 22);
        if (hasFocus()) {
            p.setPen(QPen(ngInk(palette(), 0.40), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(track.adjusted(-1.5, -1.5, 1.5, 1.5), 12.5, 12.5);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(isChecked() ? ngAccent(palette()) : ngInk(palette(), 0.22));
        p.drawRoundedRect(track, 11, 11);
        p.setBrush(QColor(255, 255, 255));
        p.drawEllipse(QRectF(isChecked() ? track.right() - 20 : track.left() + 2, track.top() + 2, 18, 18));
    }
};

//* a group of settings: a sheet with a title, a hint and the rows
class NgSection : public QFrame
{
public:
    NgSection(const QString &title, const QString &hint, QWidget *parent)
        : QFrame(parent)
    {
        m_body = new QVBoxLayout(this);
        m_body->setContentsMargins(16, 12, 16, 6);
        m_body->setSpacing(0);
        auto *head = new QVBoxLayout();
        head->setContentsMargins(0, 0, 0, 8);
        head->setSpacing(2);
        head->addWidget(groupTitle(title, this));
        if (!hint.isEmpty()) {
            head->addWidget(ngNote(hint, this));
        }
        m_body->addLayout(head);
    }
    QVBoxLayout *body() const
    {
        return m_body;
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ngInk(palette(), 0.09), 1));
        p.setBrush(ngInk(palette(), 0.045));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }

private:
    QVBoxLayout *m_body;
};

//* One setting: its name and what it does on the left, its control on the right; or under them, when it is wide
//* (Under) or takes the whole width of the section (Across: tiles, a list).
class NgRow : public QWidget
{
public:
    enum Place { Beside, Under, Across };
    NgRow(const QString &label, const QString &description, QWidget *control, Place place, QWidget *parent)
        : QWidget(parent)
    {
        const bool below = place != Beside;
        auto *layout = new QBoxLayout(below ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, this);
        layout->setContentsMargins(0, 9, 0, 9);
        layout->setSpacing(below ? 7 : 16);
        auto *text = new QVBoxLayout();
        text->setContentsMargins(0, 0, 0, 0);
        text->setSpacing(2);
        if (!label.isEmpty()) {
            auto *name = new QLabel(label, this);
            name->setWordWrap(true);
            text->addWidget(name);
        }
        if (!description.isEmpty()) {
            text->addWidget(ngNote(description, this));
        }
        if (text->count() > 0) {
            layout->addLayout(text, below ? 0 : 1);
        } else {
            delete text;
        }
        if (control) {
            control->setParent(this);
            if (!label.isEmpty() && control->accessibleName().isEmpty()) {
                control->setAccessibleName(label);
            }
            if (place == Across) {
                layout->addWidget(control);
            } else {
                layout->addWidget(control, 0, below ? Qt::AlignLeft : Qt::AlignRight | Qt::AlignVCenter);
            }
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(QRectF(0, 0, width(), 1), ngInk(palette(), 0.09)); // the line between two rows
    }
};

//* a slider with its value beside it, as the control of a row
inline QWidget *sliderRow(QSlider *s, QLabel *value, QWidget *parent)
{
    auto *row = new QWidget(parent);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(s, 1);
    value->setMinimumWidth(64);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    layout->addWidget(value);
    row->setFixedWidth(290);
    return row;
}

//* Where a page scrolls, its content fades out towards an edge that has more beyond it, in place of being cut
//* there: at the top once it is scrolled, at the bottom while there is more below. It is the content's own opacity
//* that fades (a mask on a graphics effect of the scroll area's viewport), so what is behind shows through: the
//* window's sheet, which on Breeze NG's glass is no colour one could paint over the content. While everything fits
//* the effect is off, and the page is painted as any other.
class NgScrollFade : public QObject
{
public:
    explicit NgScrollFade(QAbstractScrollArea *area, int length = 28)
        : QObject(area)
        , m_area(area)
        , m_length(length)
    {
        m_effect = new QGraphicsOpacityEffect(area->viewport());
        m_effect->setOpacity(1.0);
        m_effect->setEnabled(false);
        area->viewport()->setGraphicsEffect(m_effect);
        area->viewport()->installEventFilter(this);
        QScrollBar *bar = area->verticalScrollBar();
        connect(bar, &QScrollBar::valueChanged, this, &NgScrollFade::update);
        connect(bar, &QScrollBar::rangeChanged, this, &NgScrollFade::update);
        update();
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Resize) {
            update();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void update()
    {
        const QScrollBar *bar = m_area->verticalScrollBar();
        const int height = m_area->viewport()->height();
        const bool above = bar->value() > bar->minimum(), below = bar->value() < bar->maximum();
        if ((!above && !below) || height < 4 * m_length) {
            m_effect->setEnabled(false);
        } else {
            // (in the viewport's coordinates: clear at an edge with more beyond it, whole a fade's length inside)
            const qreal part = qreal(m_length) / height;
            QLinearGradient mask(0, 0, 0, height);
            mask.setColorAt(0.0, above ? QColor(0, 0, 0, 0) : QColor(0, 0, 0, 255));
            mask.setColorAt(part, QColor(0, 0, 0, 255));
            mask.setColorAt(1.0 - part, QColor(0, 0, 0, 255));
            mask.setColorAt(1.0, below ? QColor(0, 0, 0, 0) : QColor(0, 0, 0, 255));
            m_effect->setOpacityMask(mask);
            m_effect->setEnabled(true);
        }
        // (with an effect the viewport is not scrolled by moving its pixels: all of it is painted again)
        m_area->viewport()->update();
    }
    QAbstractScrollArea *m_area;
    QGraphicsOpacityEffect *m_effect;
    int m_length;
};

//* the row a control is in
inline QWidget *rowOf(QWidget *control)
{
    for (QWidget *widget = control; widget; widget = widget->parentWidget()) {
        if (dynamic_cast<NgRow *>(widget)) {
            return widget;
        }
    }
    return control;
}
}

#endif
