/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef NGASKUSER_H
#define NGASKUSER_H

#include <KIO/AskUserActionInterface>
#include <KIO/JobUiDelegateFactory>

namespace KIO
{
class WidgetsAskUserActionHandler;
}

/**
 * dolphin-ng: the questions a file operation asks, in Dolphin NG's own dialogs where they matter most: a file that is
 * already there (both versions side by side, the newer marked; skip, keep both, replace; the same for the others) and
 * deleting for good (what is lost, by name and size; the trash offered instead). Every other question (skip after an
 * error, a message, a certificate) goes to KIO's own dialogs, as before.
 */
class NgAskUserAction : public KIO::AskUserActionInterface
{
    Q_OBJECT
public:
    explicit NgAskUserAction(QObject *parent = nullptr);
    void setWindow(QWidget *window);

    void askUserRename(KJob *job,
                       const QString &title,
                       const QUrl &src,
                       const QUrl &dest,
                       KIO::RenameDialog_Options options,
                       KIO::filesize_t sizeSrc,
                       KIO::filesize_t sizeDest,
                       const QDateTime &ctimeSrc = {},
                       const QDateTime &ctimeDest = {},
                       const QDateTime &mtimeSrc = {},
                       const QDateTime &mtimeDest = {}) override;
    void askUserSkip(KJob *job, KIO::SkipDialog_Options options, const QString &errorText) override;
    void askUserDelete(const QList<QUrl> &urls, DeletionType deletionType, ConfirmationType confirmationType, QWidget *parent = nullptr) override;
    void requestUserMessageBox(MessageDialogType type,
                               const QString &text,
                               const QString &title,
                               const QString &primaryActionText,
                               const QString &secondatyActionText,
                               const QString &primaryActionIconName = {},
                               const QString &secondatyActionIconName = {},
                               const QString &dontAskAgainName = {},
                               const QString &details = {},
                               QWidget *parent = nullptr) override;
    void askIgnoreSslErrors(const QVariantMap &sslErrorData, QWidget *parent) override;

private:
    QWidget *m_window = nullptr;
    KIO::WidgetsAskUserActionHandler *m_stock; // (KIO's own dialogs, for the rest)
};

/**
 * dolphin-ng: the delegates of Dolphin NG's file operations carry NgAskUserAction (set once at start, in main())
 */
class NgJobUiDelegateFactory : public KIO::JobUiDelegateFactory
{
public:
    KJobUiDelegate *createDelegate() const override;
    KJobUiDelegate *createDelegate(KJobUiDelegate::Flags flags, QWidget *window) const override;
};

#endif
