/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "ngaskuser.h"

#include "kitemviews/kitemlistwidget.h"

#include <KColorScheme>
#include <KConfigGroup>
#include <KFileItem>
#include <KFileUtils>
#include <KIO/CopyJob>
#include <KIO/FileUndoManager>
#include <KIO/Global>
#include <KIO/JobUiDelegate>
#include <KIO/PreviewJob>
#include <KIO/WidgetsAskUserActionHandler>
#include <KJobWidgets>
#include <KSharedConfig>

#include <QCheckBox>
#include <algorithm>
#include <QDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLocale>
#include <QMimeDatabase>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QApplication>
#include <QEvent>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace
{
// the accent as Breeze NG's controls and Plasma draw it
QColor ngAccent()
{
    return KColorScheme(QPalette::Active, KColorScheme::Button).decoration(KColorScheme::HoverColor).color();
}

QString ngShownName(const QUrl &url)
{
    const QString name = url.fileName();
    return name.isEmpty() ? url.toDisplayString(QUrl::PreferLocalFile) : name;
}

// a place as people call it: the folder something is in, by its name
QString ngFolderOf(const QUrl &url)
{
    const QUrl up = url.adjusted(QUrl::RemoveFilename | QUrl::StripTrailingSlash);
    const QString name = up.fileName();
    return name.isEmpty() ? up.toDisplayString(QUrl::PreferLocalFile) : name;
}

QLabel *ngLabel(const QString &text, QWidget *parent, qreal scale = 1.0, bool bold = false, qreal alpha = 1.0)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    QFont font = label->font();
    if (scale != 1.0) {
        font.setPointSizeF(font.pointSizeF() * scale);
    }
    if (bold) {
        font.setWeight(QFont::Bold);
    }
    label->setFont(font);
    if (alpha < 1.0) {
        QPalette palette = label->palette();
        QColor colour = palette.color(QPalette::WindowText);
        colour.setAlphaF(alpha);
        palette.setColor(QPalette::WindowText, colour);
        label->setPalette(palette);
    }
    return label;
}

// a card on the dialog's glass: a faint veil, round corners; the accent's when marked
class NgCard : public QWidget
{
public:
    explicit NgCard(bool marked, QWidget *parent)
        : QWidget(parent)
        , m_marked(marked)
    {
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QColor fill = m_marked ? ngAccent() : palette().color(QPalette::WindowText);
        fill.setAlphaF(m_marked ? 0.16 : 0.06);
        QColor edge = ngAccent();
        edge.setAlphaF(m_marked ? 0.55 : 0.0);
        painter.setPen(m_marked ? QPen(edge, 1) : Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    }

private:
    bool m_marked;
};

// a picture of a file: its preview when one can be made, else its type's icon, on a rounded tile
class NgPreview : public QLabel
{
public:
    NgPreview(const QUrl &url, QWidget *parent)
        : QLabel(parent)
    {
        setFixedSize(176, 112);
        setAlignment(Qt::AlignCenter);
        const QMimeType type = QMimeDatabase().mimeTypeForFile(url.fileName(), QMimeDatabase::MatchExtension);
        setPixmap(QIcon::fromTheme(type.iconName(), QIcon::fromTheme(QStringLiteral("unknown"))).pixmap(56, 56));
        KFileItem item(url, type.name());
        auto *job = KIO::filePreview(KFileItemList{item}, QSize(352, 224));
        job->setScaleType(KIO::PreviewJob::ScaledAndCached);
        QPointer<NgPreview> self(this);
        QObject::connect(job, &KIO::PreviewJob::gotPreview, this, [self](const KFileItem &, const QPixmap &preview) {
            if (self) {
                QPixmap shown = preview.scaled(QSize(176, 112) * self->devicePixelRatioF(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                shown.setDevicePixelRatio(self->devicePixelRatioF());
                self->m_picture = shown;
                self->setPixmap(QPixmap());
                self->update();
            }
        });
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath shape;
        shape.addRoundedRect(QRectF(rect()), 9, 9);
        QColor ground = palette().color(QPalette::WindowText);
        ground.setAlphaF(0.06);
        painter.fillPath(shape, ground);
        if (!m_picture.isNull()) {
            painter.setClipPath(shape);
            const QSizeF size = QSizeF(m_picture.size()) / m_picture.devicePixelRatio();
            painter.drawPixmap(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), m_picture);
            return;
        }
        painter.end();
        QLabel::paintEvent(event);
    }

private:
    QPixmap m_picture;
};

QPushButton *ngButton(const QString &text, const QString &icon, QWidget *parent)
{
    auto *button = new QPushButton(QIcon::fromTheme(icon), text, parent);
    button->setAutoDefault(false);
    return button;
}

// a button that destroys. Breeze NG Aurora: a full red button with a white label (the style fills it, told by
// _breeze_ng_destructive: "bisognerebbe fare il tasto rosso, non il testo", 2026-12-20); other looks: its text in the
// negative colour on the style's own button
void ngMarkDanger(QPushButton *button);

// (marked again when the style changes while the dialog is open: a white label left on another style's button)
class NgDangerRestyle : public QObject
{
public:
    using QObject::QObject;
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::StyleChange && !m_busy) {
            m_busy = true;
            ngMarkDanger(static_cast<QPushButton *>(watched));
            m_busy = false;
        }
        return false;
    }

private:
    bool m_busy = false;
};

void ngMarkDanger(QPushButton *button)
{
    if (!button->property("_ng_danger_watched").toBool()) {
        button->setProperty("_ng_danger_watched", true);
        button->installEventFilter(new NgDangerRestyle(button));
    }
    QPalette palette = QApplication::palette(button);
    const bool auroraStyle = ngAurora() && QByteArray(button->style()->metaObject()->className()).contains("Breeze");
    button->setProperty("_breeze_ng_destructive", auroraStyle);
    if (auroraStyle) {
        for (QPalette::ColorGroup group : {QPalette::Active, QPalette::Inactive}) {
            palette.setColor(group, QPalette::ButtonText, Qt::white);
        }
    } else {
        const QColor red = KColorScheme(QPalette::Active, KColorScheme::Button).foreground(KColorScheme::NegativeText).color();
        palette.setColor(QPalette::ButtonText, red);
    }
    button->setPalette(palette);
    QFont font = button->font();
    font.setWeight(QFont::DemiBold);
    button->setFont(font);
}
}

// ---------------------------------------------------------------------------------------------------------------------

NgAskUserAction::NgAskUserAction(QObject *parent)
    : KIO::AskUserActionInterface(parent)
    , m_stock(new KIO::WidgetsAskUserActionHandler(this))
{
    // (KIO's answers are ours to give: passed on as they come)
    connect(m_stock, &KIO::AskUserActionInterface::askUserRenameResult, this, &KIO::AskUserActionInterface::askUserRenameResult);
    connect(m_stock, &KIO::AskUserActionInterface::askUserSkipResult, this, &KIO::AskUserActionInterface::askUserSkipResult);
    connect(m_stock, &KIO::AskUserActionInterface::askUserDeleteResult, this, &KIO::AskUserActionInterface::askUserDeleteResult);
    connect(m_stock, &KIO::AskUserActionInterface::messageBoxResult, this, &KIO::AskUserActionInterface::messageBoxResult);
    connect(m_stock, &KIO::AskUserActionInterface::askIgnoreSslErrorsResult, this, &KIO::AskUserActionInterface::askIgnoreSslErrorsResult);
}

void NgAskUserAction::setWindow(QWidget *window)
{
    m_window = window;
    m_stock->setWindow(window);
}

void NgAskUserAction::askUserRename(KJob *job,
                                    const QString &title,
                                    const QUrl &src,
                                    const QUrl &dest,
                                    KIO::RenameDialog_Options options,
                                    KIO::filesize_t sizeSrc,
                                    KIO::filesize_t sizeDest,
                                    const QDateTime &ctimeSrc,
                                    const QDateTime &ctimeDest,
                                    const QDateTime &mtimeSrc,
                                    const QDateTime &mtimeDest)
{
    // (resuming a partial copy, or a file over itself: KIO's dialog knows those)
    if ((options & KIO::RenameDialog_Resume) || (options & KIO::RenameDialog_OverwriteItself) || !(options & KIO::RenameDialog_Overwrite)) {
        m_stock->askUserRename(job, title, src, dest, options, sizeSrc, sizeDest, ctimeSrc, ctimeDest, mtimeSrc, mtimeDest);
        return;
    }
    QWidget *parent = m_window ? m_window : KJobWidgets::window(job);
    auto *dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    const bool folders = (options & KIO::RenameDialog_DestIsDirectory) && (options & KIO::RenameDialog_SourceIsDirectory);
    const bool many = options & KIO::RenameDialog_MultipleItems;
    dialog->setWindowTitle(folders ? ngTr("The folder is already there", "La cartella c'è già") : ngTr("The file is already there", "Il file c'è già"));

    auto *layout = new QVBoxLayout(dialog);
    layout->setSpacing(14);
    const QString name = ngShownName(dest);
    layout->addWidget(ngLabel(folders ? ngTr("The folder “%1” is already there", "La cartella «%1» c'è già").arg(name)
                                      : ngTr("“%1” is already there", "«%1» c'è già").arg(name),
                              dialog, 1.3, true));
    layout->addWidget(ngLabel(ngTr("in %1", "in %1").arg(ngFolderOf(dest)), dialog, 1.0, false, 0.7));

    // the two versions side by side, the newer one marked
    const bool newer = mtimeSrc.isValid() && mtimeDest.isValid() && mtimeSrc > mtimeDest;
    const bool older = mtimeSrc.isValid() && mtimeDest.isValid() && mtimeSrc < mtimeDest;
    auto *both = new QHBoxLayout;
    both->setSpacing(10);
    auto addCard = [&](const QUrl &url, const QString &what, KIO::filesize_t size, const QDateTime &when, bool marked) {
        auto *card = new NgCard(marked, dialog);
        auto *column = new QVBoxLayout(card);
        column->setContentsMargins(10, 10, 10, 10);
        column->setSpacing(6);
        column->addWidget(new NgPreview(url, card), 0, Qt::AlignHCenter);
        // (in the text's colour: in the accent on the marked card's tinted ground it was hardly read, 2026-12-20; the card
        // itself says which is newer)
        QLabel *heading = ngLabel(what.toUpper(), card, 0.85, true, marked ? 1.0 : 0.7);
        column->addWidget(heading);
        QStringList facts;
        if (!folders && size != KIO::filesize_t(-1)) {
            facts << KIO::convertSize(size);
        }
        if (when.isValid()) {
            facts << QLocale().toString(when, QLocale::ShortFormat);
        }
        column->addWidget(ngLabel(facts.join(QStringLiteral(" · ")), card, 0.95));
        both->addWidget(card, 1);
    };
    addCard(dest, older ? ngTr("Already here · newer", "Già qui · più recente") : ngTr("Already here", "Già qui"), sizeDest, mtimeDest, older);
    addCard(src, newer ? ngTr("Arriving · newer", "In arrivo · più recente") : ngTr("Arriving", "In arrivo"), sizeSrc, mtimeSrc, newer);
    layout->addLayout(both);

    QCheckBox *forAll = nullptr;
    if (many) {
        forAll = new QCheckBox(ngTr("Do the same for the others", "Fai lo stesso per gli altri"), dialog);
        layout->addWidget(forAll);
    }

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    QPushButton *cancel = ngButton(ngTr("Cancel", "Annulla"), QStringLiteral("dialog-cancel"), dialog);
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    QPushButton *skip = nullptr;
    if (options & KIO::RenameDialog_Skip || many) {
        skip = ngButton(ngTr("Skip", "Salta"), QStringLiteral("go-next-skip"), dialog);
        buttons->addWidget(skip);
    }
    QPushButton *keep = nullptr;
    if (!(options & KIO::RenameDialog_NoRename)) {
        keep = ngButton(ngTr("Keep both", "Tieni entrambi"), QStringLiteral("edit-copy"), dialog);
        buttons->addWidget(keep);
    }
    QPushButton *replace = ngButton(folders ? ngTr("Merge", "Unisci") : ngTr("Replace", "Sostituisci"), folders ? QStringLiteral("merge") : QStringLiteral("document-replace"), dialog);
    replace->setDefault(true);
    buttons->addWidget(replace);
    layout->addLayout(buttons);

    QPointer<KJob> guard(job);
    // (the handler belongs to the job's delegate and may be gone with the job while the dialog is still open: a click
    // then only closes the dialog)
    QPointer<NgAskUserAction> self(this);
    auto answer = [self, dialog, guard](KIO::RenameDialog_Result result, const QUrl &newUrl = {}) {
        dialog->setProperty("_ng_answered", true);
        dialog->close();
        if (self) {
            Q_EMIT self->askUserRenameResult(result, newUrl, guard.data());
        }
    };
    auto all = [forAll] {
        return forAll && forAll->isChecked();
    };
    connect(cancel, &QPushButton::clicked, dialog, [answer] {
        answer(KIO::Result_Cancel);
    });
    if (skip) {
        connect(skip, &QPushButton::clicked, dialog, [answer, all] {
            answer(all() ? KIO::Result_AutoSkip : KIO::Result_Skip);
        });
    }
    if (keep) {
        connect(keep, &QPushButton::clicked, dialog, [answer, all, dest] {
            // (the name for this one in both cases: with "the same for the others" KIO takes it for the current item
            // and renames the next ones itself; without it, this one had no name)
            const QUrl folder = dest.adjusted(QUrl::RemoveFilename);
            QUrl renamed = folder;
            renamed.setPath(folder.path() + KFileUtils::suggestName(folder, dest.fileName()));
            answer(all() ? KIO::Result_AutoRename : KIO::Result_Rename, renamed);
        });
    }
    connect(replace, &QPushButton::clicked, dialog, [answer, all] {
        answer(all() ? KIO::Result_OverwriteAll : KIO::Result_Overwrite);
    });
    // (closed by its window's button or Esc: as Cancel)
    connect(dialog, &QDialog::finished, this, [this, dialog, guard] {
        if (!dialog->property("_ng_answered").toBool()) {
            Q_EMIT askUserRenameResult(KIO::Result_Cancel, QUrl(), guard.data());
        }
    });
    dialog->show();
}

void NgAskUserAction::askUserSkip(KJob *job, KIO::SkipDialog_Options options, const QString &errorText)
{
    m_stock->askUserSkip(job, options, errorText);
}

void NgAskUserAction::askUserDelete(const QList<QUrl> &urls, DeletionType deletionType, ConfirmationType confirmationType, QWidget *parent)
{
    // moving to the trash is KIO's to ask (it asks nothing, by default)
    if (deletionType == Trash) {
        m_stock->askUserDelete(urls, deletionType, confirmationType, parent);
        return;
    }
    // the confirmation the user may have turned off (KIO's own setting)
    if (confirmationType == DefaultConfirmation) {
        const KConfigGroup group(KSharedConfig::openConfig(QStringLiteral("kiorc"), KConfig::NoGlobals), QStringLiteral("Confirmations"));
        const bool ask = deletionType == EmptyTrash ? group.readEntry("ConfirmEmptyTrash", true) : group.readEntry("ConfirmDelete", true);
        if (!ask) {
            Q_EMIT askUserDeleteResult(true, urls, deletionType, parent);
            return;
        }
    }
    QWidget *window = parent ? parent->window() : m_window;
    auto *dialog = new QDialog(window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(deletionType == EmptyTrash ? ngTr("Empty the trash", "Svuota il cestino") : ngTr("Delete for good", "Elimina per sempre"));
    auto *layout = new QVBoxLayout(dialog);
    layout->setSpacing(14);

    // a red tile with the bin, the question, what it means
    auto *head = new QHBoxLayout;
    head->setSpacing(14);
    auto *tile = new QLabel(dialog);
    tile->setFixedSize(48, 48);
    tile->setAlignment(Qt::AlignCenter);
    tile->setPixmap(QIcon::fromTheme(QStringLiteral("edit-delete")).pixmap(24, 24));
    {
        QColor red = KColorScheme(QPalette::Active, KColorScheme::Window).foreground(KColorScheme::NegativeText).color();
        tile->setStyleSheet(QStringLiteral("background: rgba(%1,%2,%3,0.18); border-radius: 14px;").arg(red.red()).arg(red.green()).arg(red.blue()));
    }
    head->addWidget(tile, 0, Qt::AlignTop);
    auto *words = new QVBoxLayout;
    words->setSpacing(2);
    const int count = urls.size();
    QString question;
    QString meaning;
    if (deletionType == EmptyTrash) {
        question = ngTr("Empty the trash?", "Svuotare il cestino?");
        meaning = ngTr("Everything in it is deleted for good.", "Tutto quello che contiene viene eliminato per sempre.");
    } else {
        question = count == 1 ? ngTr("Delete “%1”?", "Eliminare «%1»?").arg(ngShownName(urls.first()))
                              : ngTrn(count, "Delete %1 item?", "Delete %1 items?", "Eliminare %1 elemento?", "Eliminare %1 elementi?").arg(count);
        meaning = deletionType == DeleteInsteadOfTrash ? ngTr("They are too large for the trash: they cannot be recovered.", "Sono troppo grandi per il cestino: non si possono recuperare.")
            : deletionType == DeleteNoTrashAvailable   ? ngTr("There is no trash here: they cannot be recovered.", "Qui non c'è un cestino: non si possono recuperare.")
                                                       : ngTr("They do not go to the trash: they cannot be recovered.", "Non vanno nel cestino: non si possono recuperare.");
    }
    words->addWidget(ngLabel(question, dialog, 1.3, true));
    QLabel *meaningLabel = ngLabel(meaning, dialog, 1.0, false, 0.75);
    meaningLabel->setWordWrap(true);
    words->addWidget(meaningLabel);
    head->addLayout(words, 1);
    layout->addLayout(head);

    // what is lost, by name and size (five at most)
    if (deletionType != EmptyTrash) {
        const QMimeDatabase types;
        for (int i = 0; i < qMin(5, count); ++i) {
            const QUrl &url = urls.at(i);
            auto *row = new NgCard(false, dialog);
            auto *line = new QHBoxLayout(row);
            line->setContentsMargins(10, 7, 10, 7);
            line->setSpacing(10);
            auto *icon = new QLabel(row);
            const QFileInfo info(url.toLocalFile());
            const QMimeType type = url.isLocalFile() ? types.mimeTypeForFile(info) : types.mimeTypeForFile(url.fileName(), QMimeDatabase::MatchExtension);
            icon->setPixmap(QIcon::fromTheme(type.iconName(), QIcon::fromTheme(QStringLiteral("unknown"))).pixmap(22, 22));
            line->addWidget(icon);
            QLabel *name = ngLabel(ngShownName(url), row);
            name->setMinimumWidth(1);
            line->addWidget(name, 1);
            QString what;
            if (url.isLocalFile() && info.isDir()) {
                what = ngTr("folder", "cartella");
            } else if (url.isLocalFile() && info.exists()) {
                what = KIO::convertSize(info.size());
            }
            line->addWidget(ngLabel(what, row, 0.95, false, 0.7));
            layout->addWidget(row);
        }
        if (count > 5) {
            layout->addWidget(ngLabel(ngTrn(count - 5, "and %1 more", "and %1 more", "e altro %1", "e altri %1").arg(count - 5), dialog, 0.95, false, 0.7));
        }
    }

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    QPushButton *toTrash = nullptr;
    const bool allLocal = std::all_of(urls.cbegin(), urls.cend(), [](const QUrl &url) {
        return url.isLocalFile();
    });
    if (deletionType == Delete && allLocal) {
        // the way back: the trash, as a link more than a button
        toTrash = ngButton(ngTr("Move to the trash instead", "Sposta nel cestino invece"), QStringLiteral("user-trash"), dialog);
        toTrash->setFlat(true);
        QPalette palette = toTrash->palette();
        palette.setColor(QPalette::ButtonText, ngAccent());
        toTrash->setPalette(palette);
        buttons->addWidget(toTrash);
    }
    buttons->addStretch(1);
    QPushButton *cancel = ngButton(ngTr("Cancel", "Annulla"), QStringLiteral("dialog-cancel"), dialog);
    cancel->setDefault(true); // (the safe one is what Enter does)
    buttons->addWidget(cancel);
    QPushButton *remove = ngButton(deletionType == EmptyTrash ? ngTr("Empty", "Svuota") : ngTr("Delete", "Elimina"), QStringLiteral("edit-delete"), dialog);
    ngMarkDanger(remove);
    buttons->addWidget(remove);
    layout->addLayout(buttons);

    QPointer<QWidget> parentGuard(parent);
    QPointer<NgAskUserAction> self(this); // (see askUserRename)
    auto answer = [self, dialog, urls, deletionType, parentGuard](bool allow) {
        dialog->setProperty("_ng_answered", true);
        dialog->close();
        if (self) {
            Q_EMIT self->askUserDeleteResult(allow, urls, deletionType, parentGuard.data());
        }
    };
    connect(cancel, &QPushButton::clicked, dialog, [answer] {
        answer(false);
    });
    connect(remove, &QPushButton::clicked, dialog, [answer] {
        answer(true);
    });
    if (toTrash) {
        connect(toTrash, &QPushButton::clicked, dialog, [answer, urls, window] {
            answer(false);
            auto *job = KIO::trash(urls);
            KIO::FileUndoManager::self()->recordJob(KIO::FileUndoManager::Trash, urls, QUrl(QStringLiteral("trash:/")), job);
            // (its errors shown: the deletion it stands for was cancelled, so nobody else reports them)
            job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, window));
        });
    }
    connect(dialog, &QDialog::finished, this, [this, dialog, urls, deletionType, parentGuard] {
        if (!dialog->property("_ng_answered").toBool()) {
            Q_EMIT askUserDeleteResult(false, urls, deletionType, parentGuard.data());
        }
    });
    dialog->show();
}

void NgAskUserAction::requestUserMessageBox(MessageDialogType type,
                                            const QString &text,
                                            const QString &title,
                                            const QString &primaryActionText,
                                            const QString &secondatyActionText,
                                            const QString &primaryActionIconName,
                                            const QString &secondatyActionIconName,
                                            const QString &dontAskAgainName,
                                            const QString &details,
                                            QWidget *parent)
{
    m_stock->requestUserMessageBox(type, text, title, primaryActionText, secondatyActionText, primaryActionIconName, secondatyActionIconName, dontAskAgainName,
                                   details, parent);
}

void NgAskUserAction::askIgnoreSslErrors(const QVariantMap &sslErrorData, QWidget *parent)
{
    m_stock->askIgnoreSslErrors(sslErrorData, parent);
}

// ---------------------------------------------------------------------------------------------------------------------

namespace
{
// (KIO's delegate takes the interfaces in a constructor of its own subclasses' only)
class NgJobUiDelegate : public KIO::JobUiDelegate
{
public:
    NgJobUiDelegate(KJobUiDelegate::Flags flags, QWidget *window, const QList<QObject *> &ifaces)
        : KIO::JobUiDelegate(flags, window, ifaces)
    {
    }
};
}

KJobUiDelegate *NgJobUiDelegateFactory::createDelegate() const
{
    return createDelegate(KJobUiDelegate::AutoHandlingDisabled, nullptr);
}

KJobUiDelegate *NgJobUiDelegateFactory::createDelegate(KJobUiDelegate::Flags flags, QWidget *window) const
{
    auto *ask = new NgAskUserAction;
    ask->setWindow(window);
    return new NgJobUiDelegate(flags, window, {ask});
}

#include "moc_ngaskuser.cpp"
