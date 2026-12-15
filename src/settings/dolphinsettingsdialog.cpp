/*
 * SPDX-FileCopyrightText: 2006 Peter Penz <peter.penz@gmx.at>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphinsettingsdialog.h"

#include "config-dolphin.h"
#include "contextmenu/contextmenusettingspage.h"
#include "dolphin_generalsettings.h"
#include "dolphinmainwindow.h"
#include "interface/interfacesettingspage.h"
#include "ng/ngactionspage.h"
#include "ng/ngsettingspage.h"
#include "trash/trashsettingspage.h"
#include "viewmodes/viewsettingspage.h"
#if HAVE_KUSERFEEDBACK
#include "userfeedback/dolphinfeedbackprovider.h"
#include "userfeedback/userfeedbacksettingspage.h"
#endif

#include <KAuthorized>
#include <KLocalizedString>
#include <KMessageBox>
#include <KRuntimePlatform>
#include <KWindowConfig>
#include <QScreen>

#include <kwidgetsaddons_version.h>

#include <QCloseEvent>
#include <QCoreApplication>
#include <QEventLoop>
#include <QPushButton>
#include <QTimer>

DolphinSettingsDialog::DolphinSettingsDialog(const QUrl &url, QWidget *parent, KActionCollection *actions)
    : KPageDialog(parent)
    , m_pages()
    , m_unsavedChanges(false)

{
    const QSize minSize = minimumSize();
    setMinimumSize(QSize(540, minSize.height()));

    setFaceType(KRuntimePlatform::runtimePlatform().contains(QLatin1String("phone")) ? Tabbed : List);
    setWindowTitle(i18nc("@title:window", "Configure"));

    // Interface
    InterfaceSettingsPage *interfaceSettingsPage = new InterfaceSettingsPage(this);
    KPageWidgetItem *interfaceSettingsFrame = addPage(interfaceSettingsPage, i18nc("@title:group Interface settings", "Interface"));
    interfaceSettingsFrame->setIcon(QIcon::fromTheme(QStringLiteral("org.kde.dolphin")));
    connect(interfaceSettingsPage, &InterfaceSettingsPage::changed, this, &DolphinSettingsDialog::enableApply);

    // View
    ViewSettingsPage *viewSettingsPage = new ViewSettingsPage(url, this);
    KPageWidgetItem *viewSettingsFrame = addPage(viewSettingsPage, i18nc("@title:group", "View"));
    viewSettingsFrame->setIcon(QIcon::fromTheme(QStringLiteral("preferences-desktop-icons")));
    connect(viewSettingsPage, &ViewSettingsPage::changed, this, &DolphinSettingsDialog::enableApply);

    // Context Menu
    auto contextMenuSettingsPage = new ContextMenuSettingsPage(this,
                                                               actions,
                                                               {QStringLiteral("add_to_places"),
                                                                QStringLiteral("sort"),
                                                                QStringLiteral("view_mode"),
                                                                QStringLiteral("open_in_new_tab"),
                                                                QStringLiteral("open_in_new_window"),
                                                                QStringLiteral("open_in_split_view"),
                                                                QStringLiteral("copy_location"),
                                                                QStringLiteral("duplicate"),
                                                                QStringLiteral("open_terminal_here"),
                                                                QStringLiteral("copy_to_inactive_split_view"),
                                                                QStringLiteral("move_to_inactive_split_view")});
    KPageWidgetItem *contextMenuSettingsFrame = addPage(contextMenuSettingsPage, i18nc("@title:group", "Context Menu"));
    contextMenuSettingsFrame->setIcon(QIcon::fromTheme(QStringLiteral("preferences-desktop-menu-edit")));
    connect(contextMenuSettingsPage, &ContextMenuSettingsPage::changed, this, &DolphinSettingsDialog::enableApply);

    // Trash
    SettingsPageBase *trashSettingsPage = nullptr;
#ifndef Q_OS_WIN
    trashSettingsPage = createTrashSettingsPage(this);
#endif
    if (trashSettingsPage) {
        trashSettings = addPage(trashSettingsPage, i18nc("@title:group", "Trash"));
        trashSettings->setIcon(QIcon::fromTheme(QStringLiteral("user-trash")));
        connect(trashSettingsPage, &TrashSettingsPage::changed, this, &DolphinSettingsDialog::enableApply);
    }

#if HAVE_KUSERFEEDBACK
    // User Feedback
    UserFeedbackSettingsPage *feedbackSettingsPage = nullptr;
    if (DolphinFeedbackProvider::instance()->isEnabled()) {
        feedbackSettingsPage = new UserFeedbackSettingsPage(this);
        auto feedbackSettingsFrame = addPage(feedbackSettingsPage, i18nc("@title:group", "User Feedback"));
        feedbackSettingsFrame->setIcon(QIcon::fromTheme(QStringLiteral("preferences-desktop-locale")));
        connect(feedbackSettingsPage, &UserFeedbackSettingsPage::changed, this, &DolphinSettingsDialog::enableApply);
    }
#endif

    // dolphin-ng
    auto *ngSettingsPage = new NgSettingsPage(this);
    KPageWidgetItem *ngSettingsFrame = addPage(ngSettingsPage, QStringLiteral("NG"));
    ngSettingsFrame->setIcon(QIcon::fromTheme(QStringLiteral("preferences-desktop-theme")));
    connect(ngSettingsPage, &NgSettingsPage::changed, this, &DolphinSettingsDialog::enableApply);
    m_pages.append(ngSettingsPage);
    auto *ngActionsPage = new NgActionsPage(this);
    KPageWidgetItem *ngActionsFrame = addPage(ngActionsPage, ngTr("NG quick actions", "Azioni rapide NG"));
    ngActionsFrame->setIcon(QIcon::fromTheme(QStringLiteral("system-run")));
    connect(ngActionsPage, &NgActionsPage::changed, this, &DolphinSettingsDialog::enableApply);
    m_pages.append(ngActionsPage);
    if (qEnvironmentVariable("DOLPHIN_NG_OPEN_SETTINGS") == QLatin1String("ng")) {
        setCurrentPage(ngSettingsFrame); // for screenshots and for the installer
    } else if (qEnvironmentVariable("DOLPHIN_NG_OPEN_SETTINGS") == QLatin1String("actions")) {
        setCurrentPage(ngActionsFrame);
    }
    // DOLPHIN_NG_SETTINGS_SHOTS=<folder>: a picture of the dialog on each section of the NG page and on the quick actions
    // page (impostazioni-dolphin-<section>.png), then Dolphin quits (with DOLPHIN_NG_SETTINGS_SHOTS_APPLY set, after applying the pages as they loaded). For looking at the pages without a desktop
    // (QT_QPA_PLATFORM=offscreen); main.cpp opens the dialog when the variable is set.
    const QString shots = qEnvironmentVariable("DOLPHIN_NG_SETTINGS_SHOTS");
    if (!shots.isEmpty()) {
        QTimer::singleShot(1200, this, [this, shots, ngSettingsPage, ngSettingsFrame, ngActionsFrame] {
            const auto save = [this, shots](const QString &name) {
                // (a moment for the style's animations: the selection sliding to the section in the list)
                QEventLoop wait;
                QTimer::singleShot(450, &wait, &QEventLoop::quit);
                wait.exec();
                grab().save(shots + QStringLiteral("/impostazioni-dolphin-") + name + QStringLiteral(".png"));
            };
            setCurrentPage(ngSettingsFrame);
            for (int section = 0; section < ngSettingsPage->sectionCount(); ++section) {
                ngSettingsPage->showSection(section);
                // (tall enough for the whole section: its content scrolls in the dialog)
                resize(1180, 760);
                QCoreApplication::processEvents();
                resize(1180, qBound(760, 760 + ngSettingsPage->sectionHeight(section) - ngSettingsPage->height() + 48, 4000));
                save(ngSettingsPage->sectionName(section));
            }
            // DOLPHIN_NG_SETTINGS_SHOTS_SCROLL: then each section in a window it does not fit, scrolled to its middle
            // (impostazioni-dolphin-<section>-scorre.png), and to its top and foot (-cima, -fondo): the fade at the
            // edges the content goes on beyond
            if (qEnvironmentVariableIsSet("DOLPHIN_NG_SETTINGS_SHOTS_SCROLL")) {
                resize(1180, 620);
                for (int section = 0; section < ngSettingsPage->sectionCount(); ++section) {
                    ngSettingsPage->showSection(section);
                    QCoreApplication::processEvents();
                    ngSettingsPage->scrollSection(section, 0.5);
                    save(ngSettingsPage->sectionName(section) + QStringLiteral("-scorre"));
                    ngSettingsPage->scrollSection(section, 0.0);
                    save(ngSettingsPage->sectionName(section) + QStringLiteral("-cima"));
                    ngSettingsPage->scrollSection(section, 1.0);
                    save(ngSettingsPage->sectionName(section) + QStringLiteral("-fondo"));
                }
            }
            resize(1180, 760);
            setCurrentPage(ngActionsFrame);
            save(QStringLiteral("azioni"));
            if (qEnvironmentVariableIsSet("DOLPHIN_NG_SETTINGS_SHOTS_APPLY")) {
                applySettings(); // (to check that what the pages load is what they store)
            }
            QCoreApplication::quit();
        });
    }

    m_pages.append(interfaceSettingsPage);
    m_pages.append(viewSettingsPage);
    m_pages.append(contextMenuSettingsPage);
    if (trashSettingsPage) {
        m_pages.append(trashSettingsPage);
    }
#if HAVE_KUSERFEEDBACK
    if (feedbackSettingsPage) {
        m_pages.append(feedbackSettingsPage);
    }
#endif

    // Create the buttons last so they are also last in the keyboard Tab focus order.
    QDialogButtonBox *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults);
    box->button(QDialogButtonBox::Apply)->setEnabled(false);
    box->button(QDialogButtonBox::Ok)->setDefault(true);
    setButtonBox(box);

    connect(box->button(QDialogButtonBox::Ok), &QAbstractButton::clicked, this, &DolphinSettingsDialog::applySettings);
    connect(box->button(QDialogButtonBox::Apply), &QAbstractButton::clicked, this, &DolphinSettingsDialog::applySettings);
    connect(box->button(QDialogButtonBox::RestoreDefaults), &QAbstractButton::clicked, this, &DolphinSettingsDialog::restoreDefaults);

    const KConfigGroup dialogConfig(KSharedConfig::openStateConfig(), QStringLiteral("SettingsDialog"));
    // dolphin-ng: the stored size needs the native window, which does not exist yet in the constructor (the
    // dialog used to open at its minimum size every time); and the NG page wants room for its tiles. create(), not
    // winId(): winId() on a dialog made the main window's children (toolbar, sidebar, view) native as its
    // "siblings", and the sidebar fell out of the window that carries its blur.
    create();
    KWindowConfig::restoreWindowSize(windowHandle(), dialogConfig);
    QSize wanted = size().expandedTo(QSize(1080, 720));
    if (const QScreen *target = parent && parent->screen() ? parent->screen() : screen()) {
        wanted = wanted.boundedTo(target->availableGeometry().size() - QSize(60, 80));
    }
    resize(wanted);
}

DolphinSettingsDialog::~DolphinSettingsDialog()
{
    KConfigGroup dialogConfig(KSharedConfig::openStateConfig(), QStringLiteral("SettingsDialog"));
    KWindowConfig::saveWindowSize(windowHandle(), dialogConfig);
}

void DolphinSettingsDialog::enableApply()
{
    buttonBox()->button(QDialogButtonBox::Apply)->setEnabled(true);
    m_unsavedChanges = true;
}

void DolphinSettingsDialog::applySettings()
{
    for (SettingsPageBase *page : std::as_const(m_pages)) {
        page->applySettings();
    }

    Q_EMIT settingsChanged();

    GeneralSettings *settings = GeneralSettings::self();
    if (settings->modifiedStartupSettings()) {
        // Reset the modified startup settings hint. The changed startup settings
        // have been applied already due to emitting settingsChanged().
        settings->setModifiedStartupSettings(false);
        settings->save();
    }
    buttonBox()->button(QDialogButtonBox::Apply)->setEnabled(false);
    m_unsavedChanges = false;
}

void DolphinSettingsDialog::restoreDefaults()
{
    for (SettingsPageBase *page : std::as_const(m_pages)) {
        page->restoreDefaults();
    }
}

void DolphinSettingsDialog::closeEvent(QCloseEvent *event)
{
    if (!m_unsavedChanges) {
        event->accept();
        return;
    }

    const auto response = KMessageBox::warningTwoActionsCancel(this,
                                                               i18n("You have unsaved changes. Do you want to apply the changes or discard them?"),
                                                               i18n("Warning"),
                                                               KStandardGuiItem::save(),
                                                               KStandardGuiItem::discard(),
                                                               KStandardGuiItem::cancel());
    switch (response) {
    case KMessageBox::PrimaryAction:
        applySettings();
        Q_FALLTHROUGH();
    case KMessageBox::SecondaryAction:
        event->accept();
        break;
    case KMessageBox::Cancel:
        event->ignore();
        break;
    default:
        break;
    }
}

SettingsPageBase *DolphinSettingsDialog::createTrashSettingsPage(QWidget *parent)
{
    if (!KAuthorized::authorizeControlModule(QStringLiteral("kcmtrash.desktop"))) {
        return nullptr;
    }

    return new TrashSettingsPage(parent);
}

#include "moc_dolphinsettingsdialog.cpp"
