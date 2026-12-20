/*
 * SPDX-FileCopyrightText: 2006 Peter Penz <peter.penz19@gmail.com>
 * SPDX-FileCopyrightText: 2006 Stefan Monov <logixoul@gmail.com>
 * SPDX-FileCopyrightText: 2015 Mathieu Tarral <mathieu.tarral@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "admin/workerintegration.h"
#include "config-dolphin.h"
#include "dbusinterface.h"
#include "dolphin_generalsettings.h"
#include "dolphin_version.h"
#include "dolphindebug.h"
#include "dolphinmainwindow.h"
#include "global.h"
#include "ngaskuser.h"
#if HAVE_KUSERFEEDBACK
#include "userfeedback/dolphinfeedbackprovider.h"
#endif

#include <KAboutData>
#include <KConfigGui>
#include <KCrash>
#include <KSharedConfig>
#include <KConfigGroup>
#include <KDBusService>
#include <KIO/PreviewJob>
#include <KIconTheme>
#include <KLocalizedString>
#include <KWindowSystem>

#define HAVE_STYLE_MANAGER __has_include(<KStyleManager>)
#if HAVE_STYLE_MANAGER
#include <KStyleManager>
#endif

#include <QApplication>
#include <QPlatformSurfaceEvent>
#include <QWidget>
#include <QWindow>
#include <cstdio>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QFile>
#include <QDBusConnectionInterface>
#include <QSessionManager>
#include <QTimer>

#if HAVE_X11
#include <private/qtx11extras_p.h>
#endif

#ifndef Q_OS_WIN
#include <unistd.h>
#endif
#include <iostream>

constexpr auto dolphinTranslationDomain{"dolphin"};

int main(int argc, char **argv)
{
#ifndef Q_OS_WIN
    // Prohibit using sudo or kdesu (but allow using the root user directly)
    if (getuid() == 0 && (!qEnvironmentVariableIsEmpty("SUDO_USER") || !qEnvironmentVariableIsEmpty("KDESU_USER"))) {
        QCoreApplication app(argc, argv); // Needed for the xi18ndc() call below.
        std::cout << qPrintable(
            xi18ndc(dolphinTranslationDomain,
                    "@info:shell %1 is a terminal command",
                    "Running <application>Dolphin</application> with <command>sudo</command> is discouraged. Please run <icode>%1</icode> instead.",
                    QStringLiteral("dolphin --sudo")))
                  << '\n';
        // We could perform a privilege de-escalation here and continue as normal. It is a bit safer though to simply let the user restart without sudo.
        return EXIT_FAILURE;
    }
#endif

    /**
     * trigger initialisation of proper icon theme
     */
    KIconTheme::initTheme();

    // dolphin-ng: a widget that gets a native window of its own (something asks for its winId()) makes Qt give one
    // to all its siblings as well, by default. In a translucent main window that turned the toolbar, the sidebar and
    // the view into separate Wayland subsurfaces as soon as the settings opened: the sidebar was no longer painted in
    // the window that carries its blur and its see-through hole (trails, flicker, a grey sidebar).
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);

    QApplication app(argc, argv);
    // dolphin-ng, for debugging: DOLPHIN_NG_DEBUG_NATIVE=1 prints every widget inside a window that gets a native
    // window of its own, with its ancestors (straight to stderr: Qt's own messages may go to the journal)
    struct NgNativeProbe : QObject {
        bool eventFilter(QObject *object, QEvent *event) override
        {
            if (event->type() == QEvent::PlatformSurface
                && static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
                auto *window = qobject_cast<QWindow *>(object);
                if (window && window->parent()) {
                    QStringList chain;
                    for (QWindow *w = window; w; w = w->parent()) {
                        chain << w->objectName();
                    }
                    std::fprintf(stderr, "dolphin-ng: native child window %s\n", qPrintable(chain.join(QStringLiteral(" < "))));
                }
            } else if (event->type() == QEvent::WinIdChange) {
                auto *widget = qobject_cast<QWidget *>(object);
                if (widget && !widget->isWindow()) {
                    QStringList chain;
                    for (QWidget *w = widget; w; w = w->parentWidget()) {
                        chain << QStringLiteral("%1(%2)").arg(QString::fromLatin1(w->metaObject()->className()), w->objectName());
                    }
                    std::fprintf(stderr, "dolphin-ng: native widget %s\n", qPrintable(chain.join(QStringLiteral(" < "))));
                }
            }
            return false;
        }
    };
    if (qEnvironmentVariableIsSet("DOLPHIN_NG_DEBUG_NATIVE")) {
        app.installEventFilter(new NgNativeProbe);
    }
    // dolphin-ng: its own icon (the folder with a fin), Dolphin's when the icon is not installed
    // (the icon is named without a dash: for "dolphin-ng" an icon theme that has "dolphin" answers with that one, as
    // the lookup drops what follows the last dash before it looks in hicolor, and the task manager showed Dolphin's)
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("dolphinng"), QIcon::fromTheme(QStringLiteral("org.kde.dolphin"), app.windowIcon())));

#if HAVE_STYLE_MANAGER
    /**
     * trigger initialisation of proper application style
     */
    KStyleManager::initStyle();
#else
    /**
     * For Windows and macOS: use Breeze if available
     * Of all tested styles that works the best for us
     */
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    QApplication::setStyle(QStringLiteral("breeze"));
#endif
#endif

    KLocalizedString::setApplicationDomain(dolphinTranslationDomain);

    // dolphin-ng: the version says it is Dolphin NG, and from which commit (testers report what they run)
#ifdef DOLPHIN_NG_COMMIT
    const QString ngVersion = QStringLiteral(DOLPHIN_VERSION_STRING " (Dolphin NG " DOLPHIN_NG_COMMIT ")");
#else
    const QString ngVersion = QStringLiteral(DOLPHIN_VERSION_STRING " (Dolphin NG)");
#endif
    // (the name shown in window titles and the task manager: "Dolphin NG", told apart from Dolphin; the component name
    // stays "dolphin", which is where the settings live)
    KAboutData aboutData(QStringLiteral("dolphin"),
                         QStringLiteral("Dolphin NG"),
                         ngVersion,
                         i18nc("@title", "File Manager"),
                         KAboutLicense::GPL,
                         i18nc("@info:credit", "© 2006–2025 The Dolphin Developers"));
    aboutData.setHomepage(QStringLiteral("https://apps.kde.org/dolphin"));
    aboutData.addAuthor(i18nc("@info:credit", "Felix Ernst"),
                        i18nc("@info:credit", "Maintainer (since 2021) and developer"),
                        QStringLiteral("felixernst@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Méven Car"),
                        i18nc("@info:credit", "Maintainer (since 2021) and developer (since 2019)"),
                        QStringLiteral("meven@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Elvis Angelaccio"),
                        i18nc("@info:credit", "Maintainer (2018–2021) and developer"),
                        QStringLiteral("elvis.angelaccio@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Emmanuel Pescosta"),
                        i18nc("@info:credit", "Maintainer (2014–2018) and developer"),
                        QStringLiteral("emmanuelpescosta099@gmail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Frank Reininghaus"),
                        i18nc("@info:credit", "Maintainer (2012–2014) and developer"),
                        QStringLiteral("frank78ac@googlemail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Peter Penz"),
                        i18nc("@info:credit", "Maintainer and developer (2006–2012)"),
                        QStringLiteral("peter.penz19@gmail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Sebastian Trüg"), i18nc("@info:credit", "Developer"), QStringLiteral("trueg@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "David Faure"), i18nc("@info:credit", "Developer"), QStringLiteral("faure@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Aaron J. Seigo"), i18nc("@info:credit", "Developer"), QStringLiteral("aseigo@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Rafael Fernández López"), i18nc("@info:credit", "Developer"), QStringLiteral("ereslibre@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Kevin Ottens"), i18nc("@info:credit", "Developer"), QStringLiteral("ervin@kde.org"));
    aboutData.addAuthor(i18nc("@info:credit", "Holger Freyther"), i18nc("@info:credit", "Developer"), QStringLiteral("freyther@gmx.net"));
    aboutData.addAuthor(i18nc("@info:credit", "Max Blazejak"), i18nc("@info:credit", "Developer"), QStringLiteral("m43ksrocks@gmail.com"));
    aboutData.addAuthor(i18nc("@info:credit", "Michael Austin"), i18nc("@info:credit", "Documentation"), QStringLiteral("tuxedup@users.sourceforge.net"));

    // dolphin-ng: the window says it is dolphin-ng.desktop (on Wayland its app id), so that the task manager shows
    // Dolphin NG's name and icon instead of taking it for Fedora's Dolphin
    aboutData.setDesktopFileName(QStringLiteral("dolphin-ng"));
    KAboutData::setApplicationData(aboutData);

    // dolphin-ng: the questions of file operations (a file already there, deleting for good) in Dolphin NG's own
    // dialogs; the rest stays KIO's (see NgAskUserAction). After KIO's widgets set their own factory, at load
    KIO::setDefaultJobUiDelegateFactory(new NgJobUiDelegateFactory);
    KCrash::initialize();

    QCommandLineParser parser;
    aboutData.setupCommandLine(&parser);

    // command line options
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("select"),
                                        i18nc("@info:shell",
                                              "The files and folders passed as arguments "
                                              "will be selected.")));
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("split"), i18nc("@info:shell", "Dolphin will get started with a split view.")));
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("new-window"), i18nc("@info:shell", "Dolphin will explicitly open in a new window.")));
    parser.addOption(QCommandLineOption(QStringList() << QStringLiteral("sudo") << QStringLiteral("admin"),
                                        i18nc("@info:shell", "Set up Dolphin for administrative tasks.")));
    parser.addOption(
        QCommandLineOption(QStringList() << QStringLiteral("daemon"), i18nc("@info:shell", "Start Dolphin Daemon (only required for DBus Interface).")));
#ifdef BUILD_TESTING
    {
        QCommandLineOption selfTestOption(QStringLiteral("self-test"));
        parser.addOption(selfTestOption);
    }
#endif
    parser.addPositionalArgument(QStringLiteral("+[Url]"), i18nc("@info:shell", "Document to open"));

    parser.process(app);
    aboutData.processCommandLine(&parser);

    const bool splitView = parser.isSet(QStringLiteral("split")) || GeneralSettings::splitView();
    const bool openFiles = parser.isSet(QStringLiteral("select"));
    const bool adminWorkerInfoWanted = parser.isSet(QStringLiteral("sudo")) || parser.isSet(QStringLiteral("admin"));
    const QStringList args = parser.positionalArguments();
    QList<QUrl> urls = Dolphin::validateUris(args);
    // We later mutate urls, so we need to store if it was empty originally
    const bool startedWithURLs = !urls.isEmpty();

    if (adminWorkerInfoWanted || std::any_of(urls.cbegin(), urls.cend(), [](const QUrl &url) {
            return url.scheme() == QStringLiteral("admin");
        })) {
        Admin::guideUserTowardsInstallingAdminWorker();
    }

    if (parser.isSet(QStringLiteral("daemon"))) {
        // Prevent KApplicationLauncherJob from cause the application to quit on job finish.
        QCoreApplication::setQuitLockEnabled(false);

        // Disable session management for the daemonized version
        // See https://bugs.kde.org/show_bug.cgi?id=417219
        auto disableSessionManagement = [](QSessionManager &sm) {
            sm.setRestartHint(QSessionManager::RestartNever);
        };
        QObject::connect(&app, &QGuiApplication::commitDataRequest, disableSessionManagement);
        QObject::connect(&app, &QGuiApplication::saveStateRequest, disableSessionManagement);

#ifdef FLATPAK
        KDBusService dolphinDBusService(KDBusService::NoExitOnFailure);
#else
        KDBusService dolphinDBusService;
#endif
        DBusInterface interface;
        interface.setAsDaemon();
        return app.exec();
    }

    if (!parser.isSet(QStringLiteral("new-window"))) {
        QString token;
        if (KWindowSystem::isPlatformWayland()) {
            token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
        } else if (KWindowSystem::isPlatformX11()) {
#if HAVE_X11
            token = QX11Info::nextStartupId();
#endif
        }

        if (Dolphin::attachToExistingInstance(urls, openFiles, splitView, QString(), token)) {
            // Successfully attached to existing instance of Dolphin
            return 0;
        }
    }

    if (!startedWithURLs) {
        // We need at least one URL to open Dolphin
        urls.append(Dolphin::homeUrl());
    }

    if (splitView && urls.size() < 2) {
        // Split view does only make sense if we have at least 2 URLs
        urls.append(urls.last());
    }

    // dolphin-ng: Stash left the default tool bar on 2026-11-18, and Root went into the location bar as an icon on
    // 2026-11-23, but a tool bar saved before (the installer copies the default the first time) still had them: taken
    // off once each. Added again by hand afterwards, they stay.
    for (const auto &[key, action] : {std::pair{"StashOffToolbar", "split_stash"}, std::pair{"RootOffToolbar", "go_root"}}) {
        KConfigGroup ng(KSharedConfig::openConfig(), QStringLiteral("DolphinNG"));
        if (!ng.readEntry(key, false)) {
            QFile file(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/kxmlgui5/dolphin/dolphinui.rc"));
            if (file.open(QIODevice::ReadOnly)) {
                const QString text = QString::fromUtf8(file.readAll());
                file.close();
                const int start = text.indexOf(QRegularExpression(QStringLiteral("<ToolBar[^>]*name=[\"']mainToolBar[\"']")));
                const int end = start < 0 ? -1 : text.indexOf(QStringLiteral("</ToolBar>"), start);
                if (end > start) {
                    QString bar = text.mid(start, end - start);
                    const int before = bar.size();
                    bar.remove(QRegularExpression(QStringLiteral("\\s*<Action\\s+name=[\"']%1[\"']\\s*/>").arg(QLatin1String(action))));
                    if (bar.size() != before && file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        file.write((text.left(start) + bar + text.mid(end)).toUtf8());
                        file.close();
                    }
                }
            }
            ng.writeEntry(key, true);
            ng.sync();
        }
    }

    DolphinMainWindow *mainWindow = new DolphinMainWindow();

    if (openFiles) {
        mainWindow->openFiles(urls, splitView);
    } else {
        mainWindow->openDirectories(urls, splitView);
    }

    mainWindow->show();
    // dolphin-ng: the launcher script sets RESOURCE_NAME, the name of Dolphin NG's windows on X11 (their window class),
    // so that the task bar tells them from the stock Dolphin's. Left in the environment it went on to every program
    // started from here: a film opened in VLC had Dolphin NG's window class, and sat in the task bar under Dolphin
    // NG's icon (reported 2026-12-02). Qt has read it by now, with the first window: taken out for whoever comes after.
    qunsetenv("RESOURCE_NAME");

    // Allow starting Dolphin on a system that is not running DBus:
    KDBusService::StartupOptions serviceOptions = KDBusService::Multiple;
    if (!QDBusConnection::sessionBus().isConnected()) {
        serviceOptions |= KDBusService::NoExitOnFailure;
    }
    KDBusService dolphinDBusService(serviceOptions);
    DBusInterface interface;

    if (!app.isSessionRestored()) {
        KConfigGui::setSessionConfig(QStringLiteral("dolphin"), QStringLiteral("dolphin"));
    }

    // Only restore session if:
    // 1. The "remember state" setting is enabled or session restoration after
    //    reboot is in use
    // 2. This is the first instance or restoring multiple instances with 
    //    session restoration after reboot enabled
    // 3. There is a session available to restore
    if (app.isSessionRestored() || GeneralSettings::rememberOpenedTabs()) {
        // Get saved state data for the last-closed Dolphin instance
        const QString serviceName = QStringLiteral("org.kde.dolphin-%1").arg(QCoreApplication::applicationPid());
        const auto instancesCount = Dolphin::dolphinGuiInstances(serviceName).size();
        if (instancesCount == 1 || (app.isSessionRestored() && instancesCount > 0)) {
            const QString className = KXmlGuiWindow::classNameOfToplevel(1);
            if (className == QLatin1String("DolphinMainWindow")) {
                mainWindow->restore(1);
                // If the user passed any URLs to Dolphin, open those in the
                // window after session-restoring it
                if (startedWithURLs) {
                    if (openFiles) {
                        mainWindow->openFiles(urls, splitView);
                    } else {
                        mainWindow->openDirectories(urls, splitView);
                    }
                }
            } else {
                qCWarning(DolphinDebug) << "Unknown class " << className << " in session saved data!";
            }
        }
    } else if (splitView) {
        // if split mode is set by default and we do not restore last session view
        // we need to call it to properly activate dolphin view
        mainWindow->openDirectories(urls, splitView);
    }

    mainWindow->setSessionAutoSaveEnabled(GeneralSettings::rememberOpenedTabs());

    if (qEnvironmentVariableIsSet("DOLPHIN_NG_SETTINGS_SHOTS")) {
        // dolphin-ng: pictures of the settings dialog, then quit (see DolphinSettingsDialog)
        QTimer::singleShot(800, mainWindow, [mainWindow] {
            QMetaObject::invokeMethod(mainWindow, "editSettings");
        });
    }

    if (adminWorkerInfoWanted) {
        Admin::guideUserTowardsUsingAdminWorker();
    }

#if HAVE_KUSERFEEDBACK
    auto feedbackProvider = DolphinFeedbackProvider::instance();
    Q_UNUSED(feedbackProvider)
#endif

#ifdef BUILD_TESTING
    if (parser.isSet(QStringLiteral("self-test"))) {
        QTimer::singleShot(std::chrono::milliseconds(500), &app, &QCoreApplication::quit);
    }
#endif

    return app.exec(); // krazy:exclude=crash;
}
