/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

/**
 * Dolphin NG extracts a PDF's text with pdftotext through NgActivity. A PDF renamed to .txt must not be overwritten by
 * the output file, an existing destination must not be replaced, and a failed/timeout/cancelled extraction must not
 * publish a partial result and must clean its staging file. No real Poppler is required: the tests provide a fake
 * pdftotext in PATH.
 */
class NgPdfTextTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void outputPathAvoidsInput();
    void outputPathAvoidsExistingFile();
    void outputPathAvoidsSymlink();
    void extractsPdfExtension();
    void stagesOutsideSourceDirectory();
    void extractsPdfNamedTxtWithoutTouchingSource();
    void doesNotOverwriteExistingDestination();
    void failureLeavesNoOutputAndCleansTemp();
    void parentDirRenamedDuringExtraction();
    void parentDirReplacedDuringExtraction();
    void missingProgramReturnsFalse();
    void startupErrorExplainsInvalidInput();
    void timeoutKillsAndCleansTemp();
    void cancelStopsAndCleansTemp();
    void contextDestroyedCancelsAndCleans();
    void usesNgActivityLifecycle();
    void seriesQueuesSecondExtraction();
    void cancellerReleaseWakesQueuedExtraction();
    void pdfAndKioCancellersSurviveEachOther();
    void contextDestroyedQueuedTaskLeavesActiveRunning();
    void quotedPdftotextCustomActionIsWrapped();
    void customCopiedPdfActionIsWrapped();
    void stagesOutsideSourceDirectoryInTempRoot();
    void queuedFailedStartIsRecordedInHistory();
    void publicationRecordsOutputWithoutAttributingStranger();
    void selectiveStopLeavesKioOnSameUrl();
    void stopTargetFollowsVisibleKioRow();
    void queuedStopRemovesExactRequest();
    void publishesPdfTaskToCrossProcessRegistry();
    void loadsRemotePdfRecordWithoutHistory();
    void legacyRemotePdfRecordNeverSignalsWorker();
    void remoteCancelMatchesNonceAndRequestId();
    void clearIfIdleKeepsRemotePdfActivity();
    void customQuotedPdftotextProgramPathIsUsed();
    void customPdfOptionsAndOutputArePreserved();
    void unsupportedCustomPdfCommandReportsVisibleError();
    void customPdftotextPathExpandsHomeByShellQuoting();
    void stopDuringPublicationWaitsForPublisherAck();
    void stopDuringPublicationPreservesReplacementDestination();
    void publicationFailsWithoutDeletingReplacementDestination();
    void latePublishedResultStopRollsBackByOwnership();
    void timeoutDuringPublicationRollsBackOutput();
    void contextDestroyedDuringPublicationAwaitsAck();

private:
    void makeFakePdftotext(const QByteArray &script);
    void useFakePath(bool addFakeBin, const QString &extra = QString());
    void writePdfAction(const QString &name, const QString &command);
    QString writeFile(const QString &name, const QByteArray &contents) const;
    QStringList entries() const;
    bool hasTempFilesInSource() const;
    QByteArray readAll(const QString &path) const;
    static QObject *makeContext();

    QTemporaryDir m_dir;
    QTemporaryDir m_binDir;
    QTemporaryDir m_emptyDir;
    QTemporaryDir m_configDir;
    QByteArray m_oldPath;
    QByteArray m_oldHome;
};

void NgPdfTextTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QVERIFY(m_binDir.isValid());
    QVERIFY(m_emptyDir.isValid());
    QVERIFY(m_configDir.isValid());
    m_oldPath = qgetenv("PATH");
    m_oldHome = qgetenv("HOME");
    qputenv("XDG_CONFIG_HOME", m_configDir.path().toUtf8());
}

void NgPdfTextTest::init()
{
    qputenv("PATH", m_oldPath);
    if (!m_oldHome.isEmpty()) {
        qputenv("HOME", m_oldHome);
    } else {
        qunsetenv("HOME");
    }
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS");
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS");
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_ACK_DELAY_MS");
}

void NgPdfTextTest::cleanup()
{
    qputenv("PATH", m_oldPath);
    if (!m_oldHome.isEmpty()) {
        qputenv("HOME", m_oldHome);
    } else {
        qunsetenv("HOME");
    }
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS");
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS");
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_ACK_DELAY_MS");
    qunsetenv("DOLPHIN_NG_JOBS_SERIES");
    ngSettingsInvalidate();
    const QStringList names = entries();
    for (const QString &name : names) {
        const QString path = m_dir.filePath(name);
        const QFileInfo info(path);
        if (info.isDir() && !info.isSymLink()) {
            QDir(path).removeRecursively();
        } else {
            QFile::remove(path);
        }
    }
    QDir actions(ngActionsFolder());
    for (const QString &name : actions.entryList({QStringLiteral("*.desktop")}, QDir::Files)) {
        QFile::remove(actions.filePath(name));
    }
    ngQuickActionsChanged();
    const QDir temp(QDir::tempPath());
    for (const QString &name : temp.entryList({QStringLiteral("ng-pdf-temp-root-*")}, QDir::Files)) {
        QFile::remove(temp.filePath(name));
    }
}

void NgPdfTextTest::makeFakePdftotext(const QByteArray &script)
{
    QFile file(m_binDir.filePath(QStringLiteral("pdftotext")));
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(file.errorString()));
    QCOMPARE(file.write(script), script.size());
    file.close();
    QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

void NgPdfTextTest::useFakePath(bool addFakeBin, const QString &extra)
{
    QStringList parts;
    if (addFakeBin) {
        parts << m_binDir.path();
    }
    if (!extra.isEmpty()) {
        parts << extra;
    }
    parts << QString::fromLatin1(m_oldPath);
    qputenv("PATH", parts.join(QLatin1Char(':')).toLatin1());
}

void NgPdfTextTest::writePdfAction(const QString &name, const QString &command)
{
    const QString folder = ngActionsFolder();
    QVERIFY(QDir().mkpath(folder));
    QFile file(folder + QLatin1Char('/') + name + QStringLiteral(".desktop"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("[Desktop Entry]\nType=Service\nName=" + name.toUtf8() + "\nIcon=text-plain\nX-NG-Kind=pdf\nX-NG-Command="
               + command.toUtf8() + "\n");
    file.close();
}

QString NgPdfTextTest::writeFile(const QString &name, const QByteArray &contents) const
{
    const QString path = m_dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }
    if (file.write(contents) != contents.size()) {
        return QString();
    }
    file.close();
    return path;
}

QStringList NgPdfTextTest::entries() const
{
    return QDir(m_dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
}

bool NgPdfTextTest::hasTempFilesInSource() const
{
    for (const QString &name : entries()) {
        if (name.startsWith(QLatin1String("ng-pdftotext-")) || name.startsWith(QLatin1String("dolphin-ng-pdftotext-"))
            || name.startsWith(QLatin1String(".dolphin-ng-publish-"))) {
            return true;
        }
    }
    return false;
}

QByteArray NgPdfTextTest::readAll(const QString &path) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    return file.readAll();
}

QObject *NgPdfTextTest::makeContext()
{
    return new QObject();
}

void NgPdfTextTest::outputPathAvoidsInput()
{
    const QString input = writeFile(QStringLiteral("report.txt"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    const QString output = ngPdfTextOutputPath(input);
    QVERIFY(!output.isEmpty());
    QVERIFY(output != input);
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));
}

void NgPdfTextTest::outputPathAvoidsExistingFile()
{
    const QString input = writeFile(QStringLiteral("report.pdf"), "%PDF-1.4\n");
    const QString existing = writeFile(QStringLiteral("report.txt"), "keep me");
    QVERIFY(!input.isEmpty());
    QVERIFY(!existing.isEmpty());
    const QString output = ngPdfTextOutputPath(input);
    QVERIFY(!output.isEmpty());
    QVERIFY(output != existing);
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));
    QCOMPARE(readAll(existing), QByteArray("keep me"));
}

void NgPdfTextTest::outputPathAvoidsSymlink()
{
    const QString real = writeFile(QStringLiteral("real.pdf"), "%PDF-1.4\n");
    const QString input = m_dir.filePath(QStringLiteral("report.txt"));
    QVERIFY(QFile::link(real, input));
    const QString linkCandidate = m_dir.filePath(QStringLiteral("report (text).txt"));
    QVERIFY(QFile::link(real, linkCandidate));
    const QString output = ngPdfTextOutputPath(input);
    QVERIFY(!output.isEmpty());
    QVERIFY(output != input);
    QVERIFY(output != linkCandidate);
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text 2).txt"));
}

void NgPdfTextTest::extractsPdfExtension()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("doc.pdf"), pdf);
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!output.isEmpty());
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("doc.txt"));
    QCOMPARE(readAll(output), QByteArray("Extracted text\n"));
    QCOMPARE(readAll(input), pdf);
    QVERIFY(!hasTempFilesInSource());
}

void NgPdfTextTest::stagesOutsideSourceDirectory()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("staged.pdf"), pdf);
    QVERIFY(!input.isEmpty());
    // the fake fails if the temporary output is in the source directory: staging must be elsewhere
    makeFakePdftotext("#!/bin/sh\n"
                      "if [ \"$(dirname \"$3\")\" = \"$(dirname \"$2\")\" ]; then exit 9; fi\n"
                      "printf 'Extracted text\\n' > \"$3\"\n"
                      "exit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("staged.txt"));
    QCOMPARE(readAll(input), pdf);
    QVERIFY(!hasTempFilesInSource());
}

void NgPdfTextTest::extractsPdfNamedTxtWithoutTouchingSource()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("report.txt"), pdf);
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));
    QCOMPARE(readAll(input), pdf); // the source PDF is byte-for-byte intact
    QVERIFY(!hasTempFilesInSource());
}

void NgPdfTextTest::doesNotOverwriteExistingDestination()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("report.pdf"), pdf);
    const QString existing = writeFile(QStringLiteral("report.txt"), "user notes");
    QVERIFY(!input.isEmpty());
    QVERIFY(!existing.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));
    QCOMPARE(readAll(existing), QByteArray("user notes"));
}

void NgPdfTextTest::failureLeavesNoOutputAndCleansTemp()
{
    const QByteArray pdf = "%PDF-1.4\nbroken";
    const QString input = writeFile(QStringLiteral("broken.txt"), pdf);
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf partial > \"$3\"\nexit 1\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("broken (text).txt"))));
    QVERIFY(!hasTempFilesInSource());
    QCOMPARE(readAll(input), pdf);
}

void NgPdfTextTest::parentDirRenamedDuringExtraction()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString oldDirPath = m_dir.filePath(QStringLiteral("moving"));
    QVERIFY(QDir().mkpath(oldDirPath));
    const QString oldInput = oldDirPath + QStringLiteral("/paper.txt");
    QFile inputFile(oldInput);
    QVERIFY(inputFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(inputFile.write(pdf), pdf.size());
    inputFile.close();
    makeFakePdftotext("#!/bin/sh\nsleep 0.3\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(oldInput, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(oldInput);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    const QString newDirPath = m_dir.filePath(QStringLiteral("moved"));
    QVERIFY(QDir().rename(oldDirPath, newDirPath));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!hasTempFilesInSource());
    QCOMPARE(QDir(newDirPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList{QStringLiteral("paper.txt")});
    QCOMPARE(readAll(newDirPath + QStringLiteral("/paper.txt")), pdf);
}

void NgPdfTextTest::parentDirReplacedDuringExtraction()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\noriginal";
    const QString oldDirPath = m_dir.filePath(QStringLiteral("replaced"));
    QVERIFY(QDir().mkpath(oldDirPath));
    const QString oldInput = oldDirPath + QStringLiteral("/paper.txt");
    QFile inputFile(oldInput);
    QVERIFY(inputFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(inputFile.write(pdf), pdf.size());
    inputFile.close();
    makeFakePdftotext("#!/bin/sh\nsleep 0.3\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(oldInput, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(oldInput);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    const QString newDirPath = m_dir.filePath(QStringLiteral("replaced-moved"));
    QVERIFY(QDir().rename(oldDirPath, newDirPath));
    QVERIFY(QDir().mkpath(oldDirPath));
    QFile replacement(oldDirPath + QStringLiteral("/paper.txt"));
    QVERIFY(replacement.open(QIODevice::WriteOnly | QIODevice::Truncate));
    replacement.write("not the original pdf");
    replacement.close();
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!hasTempFilesInSource());
    QCOMPARE(QDir(newDirPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList{QStringLiteral("paper.txt")});
    QCOMPARE(QDir(oldDirPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList{QStringLiteral("paper.txt")});
    QCOMPARE(readAll(newDirPath + QStringLiteral("/paper.txt")), pdf);
}

void NgPdfTextTest::startupErrorExplainsInvalidInput()
{
    QObject context;
    QString error;
    QVERIFY(!ngStartPdfTextExtraction(m_dir.filePath(QStringLiteral("missing.pdf")), &context, [](const QString &, const QString &) {}, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!error.contains(QStringLiteral("pdftotext")));
}

void NgPdfTextTest::missingProgramReturnsFalse()
{
    const QString input = writeFile(QStringLiteral("doc.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    qputenv("PATH", m_emptyDir.path().toLatin1());
    bool called = false;
    QObject context;
    QVERIFY(!ngStartPdfTextExtraction(input, &context, [&](const QString &, const QString &) {
        called = true;
    }));
    QVERIFY(!called);
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(QUrl::fromLocalFile(input)));
}

void NgPdfTextTest::timeoutKillsAndCleansTemp()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("slow.txt"), pdf);
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 5\nprintf late > \"$3\"\nexit 0\n");
    useFakePath(true);
    qputenv("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS", "150");

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("slow (text).txt"))));
    QVERIFY(!hasTempFilesInSource());
    QCOMPARE(readAll(input), pdf);
    QVERIFY(!NgActivity::self()->contains(QUrl::fromLocalFile(input)));
}

void NgPdfTextTest::cancelStopsAndCleansTemp()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("cancel.txt"), pdf);
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 5\nprintf late > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    QVERIFY(NgActivity::self()->canCancel(url));
    NgActivity::self()->cancel(url);
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 2000);
    QVERIFY(called);
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("cancel (text).txt"))));
    QVERIFY(!hasTempFilesInSource());
    QCOMPARE(readAll(input), pdf);
}

void NgPdfTextTest::contextDestroyedCancelsAndCleans()
{
    const QByteArray pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\ncontent";
    const QString input = writeFile(QStringLiteral("context.txt"), pdf);
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 5\nprintf late > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject *context = makeContext();
    QVERIFY(ngStartPdfTextExtraction(input, context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    delete context;
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 2000);
    QVERIFY(!called); // the callback must not run after its context is gone
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("context (text).txt"))));
    QVERIFY(!hasTempFilesInSource());
    QCOMPARE(readAll(input), pdf);
}

void NgPdfTextTest::usesNgActivityLifecycle()
{
    const QString input = writeFile(QStringLiteral("jobs.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 0.2\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(NgActivity::self()->canCancel(url));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::seriesQueuesSecondExtraction()
{
    const QString first = writeFile(QStringLiteral("series-1.pdf"), "%PDF-1.4\n");
    const QString second = writeFile(QStringLiteral("series-2.pdf"), "%PDF-1.4\n");
    QVERIFY(!first.isEmpty());
    QVERIFY(!second.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 0.25\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    qputenv("DOLPHIN_NG_JOBS_SERIES", "1");
    ngSettingsInvalidate();

    bool firstCalled = false, secondCalled = false;
    QString firstError, secondError;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(first, &context, [&](const QString &, const QString &err) {
        firstCalled = true;
        firstError = err;
    }));
    QVERIFY(ngStartPdfTextExtraction(second, &context, [&](const QString &, const QString &err) {
        secondCalled = true;
        secondError = err;
    }));
    bool hasQueued = false;
    for (const NgActivity::Job &job : NgActivity::self()->jobs()) {
        hasQueued = hasQueued || job.queued;
    }
    QVERIFY(hasQueued);
    QTRY_VERIFY_WITH_TIMEOUT(firstCalled && secondCalled, 5000);
    QVERIFY2(firstError.isEmpty(), qPrintable(firstError));
    QVERIFY2(secondError.isEmpty(), qPrintable(secondError));
}

void NgPdfTextTest::cancellerReleaseWakesQueuedExtraction()
{
    const QString input = writeFile(QStringLiteral("wake.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    const QUrl url = QUrl::fromLocalFile(input);
    bool stopped = false;
    const quint64 kioToken = NgActivity::self()->setCanceller(url, [&] {
        stopped = true;
    });
    NgActivity::self()->set(url, 0, QStringLiteral("Copying"));
    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QVERIFY(!called); // queued behind the KIO canceller
    NgActivity::self()->clearCanceller(url, kioToken);
    NgActivity::self()->clearIfIdle(url);
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!output.isEmpty());
    QVERIFY(!stopped);
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::pdfAndKioCancellersSurviveEachOther()
{
    const QString input = writeFile(QStringLiteral("shared.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 0.25\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    const QUrl url = QUrl::fromLocalFile(input);
    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    bool kioStopped = false;
    const quint64 kioToken = NgActivity::self()->setCanceller(url, [&] {
        kioStopped = true;
    });
    // KIO finishing while extraction runs must not remove the extraction's entry/canceller
    NgActivity::self()->clearCanceller(url, kioToken);
    NgActivity::self()->clearIfIdle(url);
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(NgActivity::self()->canCancel(url));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!kioStopped);
    QVERIFY(!output.isEmpty());

    // reverse order: extraction finishing must not remove a still-running KIO canceller
    const QString input2 = writeFile(QStringLiteral("shared2.pdf"), "%PDF-1.4\n");
    QVERIFY(!input2.isEmpty());
    const QUrl url2 = QUrl::fromLocalFile(input2);
    bool called2 = false;
    QString error2;
    QVERIFY(ngStartPdfTextExtraction(input2, &context, [&](const QString &, const QString &err) {
        called2 = true;
        error2 = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url2), 2000);
    bool kioStopped2 = false;
    NgActivity::self()->setCanceller(url2, [&] {
        kioStopped2 = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(called2, 5000);
    QVERIFY2(error2.isEmpty(), qPrintable(error2));
    QVERIFY(!kioStopped2);
    QVERIFY(NgActivity::self()->canCancel(url2));
    NgActivity::self()->cancel(url2);
    QVERIFY(kioStopped2);
}

void NgPdfTextTest::contextDestroyedQueuedTaskLeavesActiveRunning()
{
    const QString input = writeFile(QStringLiteral("queued-context.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 0.3\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    const QUrl url = QUrl::fromLocalFile(input);

    bool firstCalled = false, secondCalled = false;
    QString firstError, secondError;
    QObject firstContext;
    QVERIFY(ngStartPdfTextExtraction(input, &firstContext, [&](const QString &, const QString &err) {
        firstCalled = true;
        firstError = err;
    }));
    QVERIFY(NgActivity::self()->contains(url));
    QObject *secondContext = makeContext();
    QVERIFY(ngStartPdfTextExtraction(input, secondContext, [&](const QString &, const QString &err) {
        secondCalled = true;
        secondError = err;
    }));
    // destroying the queued request's context must remove only that request, not the running one
    delete secondContext;
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(NgActivity::self()->canCancel(url));
    QTRY_VERIFY_WITH_TIMEOUT(firstCalled, 5000);
    QVERIFY2(firstError.isEmpty(), qPrintable(firstError));
    QVERIFY(!secondCalled);
    QVERIFY(secondError.isEmpty());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::quotedPdftotextCustomActionIsWrapped()
{
    const QString folder = ngActionsFolder();
    QVERIFY(QDir().mkpath(folder));
    QFile file(folder + QStringLiteral("/quoted-pdf.desktop"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("[Desktop Entry]\n"
               "Type=Service\n"
               "Name=Quoted tool action\n"
               "Icon=text-plain\n"
               "X-NG-Kind=pdf\n"
               "X-NG-Command=\"/opt/my tools/pdftotext\" -layout {file} {name}.txt\n");
    file.close();
    ngQuickActionsChanged();

    const QList<NgQuickAction> actions = ngQuickActionsFor(QStringLiteral("/tmp/ng-pdf-quoted.pdf"), QStringLiteral("application/pdf"));
    bool found = false;
    for (const NgQuickAction &action : actions) {
        if (action.id == QLatin1String("custom:quoted-pdf")) {
            found = action.program == QLatin1String("@pdf-text") && action.arguments.isEmpty()
                && action.pdfProgram == QStringLiteral("/opt/my tools/pdftotext")
                && action.pdfArguments == QStringList{QStringLiteral("-layout")} && action.pdfArgumentsExplicit
                && action.pdfOutputName == QStringLiteral("ng-pdf-quoted.txt") && action.pdfError.isEmpty();
        }
    }
    QVERIFY(found);
}

void NgPdfTextTest::customCopiedPdfActionIsWrapped()
{
    const QString folder = ngActionsFolder();
    QVERIFY(QDir().mkpath(folder));
    QFile file(folder + QStringLiteral("/copied-pdf.desktop"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("[Desktop Entry]\n"
               "Type=Service\n"
               "Name=Copy of Extract the text\n"
               "Icon=text-plain\n"
               "X-NG-Kind=pdf\n"
               "X-NG-Command=pdftotext -layout {file} {name}.txt\n");
    file.close();
    ngQuickActionsChanged();

    const QList<NgQuickAction> actions = ngQuickActionsFor(QStringLiteral("/tmp/ng-pdf-custom.pdf"), QStringLiteral("application/pdf"));
    bool foundBuiltin = false, foundCustom = false;
    for (const NgQuickAction &action : actions) {
        if (action.id == QLatin1String("pdf-text")) {
            foundBuiltin = action.program == QLatin1String("@pdf-text") && action.arguments.isEmpty();
        }
        if (action.id == QLatin1String("custom:copied-pdf")) {
            foundCustom = action.program == QLatin1String("@pdf-text") && action.arguments.isEmpty() && action.pdfProgram.isEmpty()
                && action.pdfArguments == QStringList{QStringLiteral("-layout")} && action.pdfArgumentsExplicit
                && action.pdfOutputName == QStringLiteral("ng-pdf-custom.txt") && action.pdfError.isEmpty();
        }
    }
    QVERIFY(foundBuiltin);
    QVERIFY(foundCustom); // copied template is routed through the safe extraction worker, not a shell command
}

void NgPdfTextTest::stagesOutsideSourceDirectoryInTempRoot()
{
    const QString name = QStringLiteral("ng-pdf-temp-root-%1").arg(QCoreApplication::applicationPid());
    const QString input = QDir(QDir::tempPath()).filePath(name + QStringLiteral(".pdf"));
    const QString expectedOutput = QDir(QDir::tempPath()).filePath(name + QStringLiteral(".txt"));
    QFile::remove(expectedOutput);
    QFile file(input);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write("%PDF-1.4\n"), qint64(9));
    file.close();
    const QDir temp(QDir::tempPath());
    const QStringList before = temp.entryList({QStringLiteral("dolphin-ng-pdftotext-*")}, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    makeFakePdftotext("#!/bin/sh\n"
                      "if [ \"$(dirname \"$3\")\" = \"$(dirname \"$2\")\" ]; then exit 9; fi\n"
                      "printf 'Extracted text\\n' > \"$3\"\n"
                      "exit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(output, expectedOutput);
    QCOMPARE(readAll(output), QByteArray("Extracted text\n"));
    const QStringList after = temp.entryList({QStringLiteral("dolphin-ng-pdftotext-*")}, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    QCOMPARE(after, before); // the private staging subdirectory is gone
    QFile::remove(output);
    QFile::remove(input);
}

void NgPdfTextTest::queuedFailedStartIsRecordedInHistory()
{
    NgActivity::self()->clearHistory();
    const QString input = writeFile(QStringLiteral("queued-fail.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    const QString marker = m_dir.filePath(QStringLiteral("first-started.marker"));
    makeFakePdftotext(QByteArray("#!/bin/sh\ntouch \"") + QFile::encodeName(marker) + "\"\nsleep 0.3\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool firstCalled = false, secondCalled = false;
    QString firstOutput, firstError, secondOutput, secondError;
    QObject firstContext, secondContext;
    QVERIFY(ngStartPdfTextExtraction(input, &firstContext, [&](const QString &out, const QString &err) {
        firstCalled = true;
        firstOutput = out;
        firstError = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(marker), 3000);
    QVERIFY(ngStartPdfTextExtraction(input, &secondContext, [&](const QString &out, const QString &err) {
        secondCalled = true;
        secondOutput = out;
        secondError = err;
    }));
    bool queued = false;
    for (const NgActivity::Job &job : NgActivity::self()->jobs()) {
        queued = queued || (job.queued && job.url == url);
    }
    QVERIFY(queued);
    // the queued launch finds no executable pdftotext anymore
    QVERIFY(QFile::setPermissions(m_binDir.filePath(QStringLiteral("pdftotext")),
                                  QFileDevice::ReadOwner | QFileDevice::WriteOwner));
    qputenv("PATH", m_emptyDir.path().toLatin1());
    QTRY_VERIFY_WITH_TIMEOUT(firstCalled, 5000);
    QVERIFY2(firstError.isEmpty(), qPrintable(firstError));
    QTRY_VERIFY_WITH_TIMEOUT(secondCalled, 5000);
    QVERIFY(!secondError.isEmpty());
    QVERIFY(secondOutput.isEmpty());
    bool failedLine = false;
    for (const NgActivity::Done &done : NgActivity::self()->history(20)) {
        if (done.url == url && done.id.startsWith(QLatin1String("no-")) && done.stopped && done.results.isEmpty()) {
            failedLine = true;
        }
    }
    QVERIFY(failedLine);
}

void NgPdfTextTest::publicationRecordsOutputWithoutAttributingStranger()
{
    NgActivity::self()->clearHistory();
    const QString input = writeFile(QStringLiteral("report.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    const QString stray = m_dir.filePath(QStringLiteral("report.txt"));
    makeFakePdftotext("#!/bin/sh\nsleep 0.3\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    const QString strayText = QStringLiteral("stranger");
    QFile strayFile(stray);
    QVERIFY(strayFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(strayFile.write(strayText.toUtf8()), qint64(strayText.toUtf8().size()));
    strayFile.close();
    NgActivity::self()->offerNewFile(QUrl::fromLocalFile(stray));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));
    QCOMPARE(readAll(stray), strayText.toUtf8());
    QVERIFY(ngFileMadeFrom(stray).isEmpty());
    QVERIFY(ngFileMadeFrom(output).isEmpty());
    for (const auto &link : NgActivity::self()->links()) {
        QVERIFY(link.first != QUrl::fromLocalFile(stray));
        QVERIFY(link.first != QUrl::fromLocalFile(output));
    }
    bool foundOutput = false, foundStray = false;
    for (const NgActivity::Done &done : NgActivity::self()->history(20)) {
        if (done.url == url) {
            foundOutput = foundOutput || done.results.contains(QFileInfo(output).fileName());
            foundStray = foundStray || done.results.contains(QFileInfo(stray).fileName());
        }
    }
    QVERIFY(foundOutput);
    QVERIFY(!foundStray);
}

void NgPdfTextTest::selectiveStopLeavesKioOnSameUrl()
{
    const QString input = writeFile(QStringLiteral("stop-shared.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 5\nprintf late > \"$3\"\nexit 0\n");
    useFakePath(true);
    bool called = false;
    QObject context;
    QString output, error;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    bool kioStopped = false;
    const quint64 kioToken = NgActivity::self()->setCanceller(url, [&] {
        kioStopped = true;
    });
    NgActivity::self()->cancel(url); // the PDF view is the visible one, so its Stop affects only extraction
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!kioStopped);
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("stop-shared.txt"))));
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("stop-shared (text).txt"))));
    QVERIFY(NgActivity::self()->canCancel(url)); // the KIO canceller is still registered
    NgActivity::self()->clearCanceller(url, kioToken);
    NgActivity::self()->clearIfIdle(url);
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::stopTargetFollowsVisibleKioRow()
{
    const QString input = writeFile(QStringLiteral("overlap.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 5\nprintf late > \"$3\"\nexit 0\n");
    useFakePath(true);
    bool called = false;
    QObject context;
    QString output, error;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    const QString pdfView = NgActivity::self()->entry(url).text;
    bool kioStopped = false;
    const quint64 kioToken = NgActivity::self()->setCanceller(url, [&] {
        kioStopped = true;
    });
    NgActivity::self()->set(url, 42, QStringLiteral("Copying"), kioToken);
    QCOMPARE(NgActivity::self()->entry(url).text, QStringLiteral("Copying"));
    QCOMPARE(NgActivity::self()->entry(url).percent, 42);
    // the row now shows KIO: its stop control must stop KIO and leave the PDF extraction running
    NgActivity::self()->cancel(url);
    QVERIFY(kioStopped);
    QVERIFY(!called);
    QVERIFY(NgActivity::self()->contains(url));
    QCOMPARE(NgActivity::self()->entry(url).text, pdfView);
    QVERIFY(NgActivity::self()->canCancel(url));
    // with the PDF view visible again, Stop cancels the extraction
    NgActivity::self()->cancel(url);
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("overlap.txt"))));
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::queuedStopRemovesExactRequest()
{
    NgActivity::self()->clearHistory();
    const QString input = writeFile(QStringLiteral("order.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 0.35\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    const QUrl url = QUrl::fromLocalFile(input);
    bool firstCalled = false, secondCalled = false, thirdCalled = false;
    QString firstError, secondError, secondOutput, thirdError;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &, const QString &err) {
        firstCalled = true;
        firstError = err;
    }));
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        secondCalled = true;
        secondOutput = out;
        secondError = err;
    }));
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &, const QString &err) {
        thirdCalled = true;
        thirdError = err;
    }));
    QList<quint64> queuedIds;
    for (const NgActivity::Job &job : NgActivity::self()->jobs()) {
        if (job.queued && job.url == url) {
            queuedIds.append(job.id);
        }
    }
    QCOMPARE(queuedIds.size(), 2);
    QVERIFY(queuedIds.at(0) != 0 && queuedIds.at(1) != 0 && queuedIds.at(0) != queuedIds.at(1));
    NgActivity::self()->cancel(url, true, queuedIds.at(1)); // remove only the third request
    QList<quint64> remainingQueued;
    for (const NgActivity::Job &job : NgActivity::self()->jobs()) {
        if (job.queued && job.url == url) {
            remainingQueued.append(job.id);
        }
    }
    QCOMPARE(remainingQueued, QList<quint64>{queuedIds.at(0)});
    QTRY_VERIFY_WITH_TIMEOUT(secondCalled, 5000);
    QVERIFY(firstCalled);
    QVERIFY2(firstError.isEmpty(), qPrintable(firstError));
    QVERIFY2(secondError.isEmpty(), qPrintable(secondError));
    QVERIFY(!secondOutput.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 5000);
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("order (text 2).txt"))));
    QVERIFY(!thirdCalled);
    QVERIFY(thirdError.isEmpty());
}

void NgPdfTextTest::publishesPdfTaskToCrossProcessRegistry()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QVERIFY(QDir().mkpath(runtime));
    const QString input = writeFile(QStringLiteral("cross-publish.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 0.6\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString stateFile = runtime + QStringLiteral("/dolphin-ng-activity-%1").arg(QCoreApplication::applicationPid());
    auto ownPdfRecord = [&]() -> QString {
        QFile file(stateFile);
        if (!file.open(QIODevice::ReadOnly)) {
            return QString();
        }
        for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QStringList f = line.split(QLatin1Char('\t'));
            if (f.size() >= 8 && f.at(0) == QLatin1String("pdf") && f.at(4) == url.toString()) {
                return line;
            }
        }
        return QString();
    };
    QTRY_VERIFY_WITH_TIMEOUT(!ownPdfRecord().isEmpty(), 3000);
    const QStringList fields = ownPdfRecord().split(QLatin1Char('\t'));
    QCOMPARE(fields.at(1).toLongLong(), QCoreApplication::applicationPid());
    QVERIFY(fields.at(2).toLongLong() > 0);
    QVERIFY(fields.at(3).startsWith(QStringLiteral("pdf-%1-").arg(QCoreApplication::applicationPid())));
    QCOMPARE(fields.at(6), QStringLiteral("pdftotext"));
    QVERIFY(!fields.at(8).isEmpty()); // owning instance nonce
    const quint64 requestId = fields.at(9).toULongLong();
    QVERIFY(requestId > 0);
    QCOMPARE(fields.at(3), QStringLiteral("pdf-%1-%2").arg(QCoreApplication::applicationPid()).arg(requestId));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!output.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(ownPdfRecord().isEmpty(), 3000);
}

void NgPdfTextTest::loadsRemotePdfRecordWithoutHistory()
{
    NgActivity::self()->clearHistory();
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QVERIFY(QDir().mkpath(runtime));
    QProcess owner;
    owner.start(QStringLiteral("sleep"), {QStringLiteral("20")});
    QVERIFY(owner.waitForStarted(2000));
    const qint64 ownerPid = owner.processId();
    QVERIFY(ownerPid > 0 && ownerPid != QCoreApplication::applicationPid());
    QProcess worker;
    worker.start(QStringLiteral("sleep"), {QStringLiteral("20")});
    QVERIFY(worker.waitForStarted(2000));
    const qint64 workerPid = worker.processId();
    QVERIFY(workerPid > 0);
    auto stopProcess = [](QProcess &process) {
        process.terminate();
        if (!process.waitForFinished(2000)) {
            process.kill();
            process.waitForFinished(1000);
        }
    };
    const QUrl url = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("remote.pdf")));
    const qint64 started = QDateTime::currentMSecsSinceEpoch() - 1000;
    const QString stateFile = runtime + QStringLiteral("/dolphin-ng-activity-%1").arg(ownerPid);
    QFile file(stateFile);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QStringList fields{QStringLiteral("pdf"),
                             QString::number(ownerPid),
                             QString::number(workerPid),
                             QStringLiteral("pdf-%1-77").arg(ownerPid),
                             url.toString(),
                             QStringLiteral("Extract the text…"),
                             QStringLiteral("pdftotext"),
                             QString::number(started),
                             QStringLiteral("remote-nonce-77"),
                             QStringLiteral("77")};
    const QByteArray line = fields.join(QLatin1Char('\t')).toUtf8() + '\n';
    QCOMPARE(file.write(line), line.size());
    file.close();

    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 4000);
    QCOMPARE(NgActivity::self()->entry(url).startedAt, started);
    QVERIFY(NgActivity::self()->canCancel(url));
    bool inJobs = false;
    for (const NgActivity::Job &job : NgActivity::self()->jobs()) {
        inJobs = inJobs || (job.url == url && !job.queued);
    }
    QVERIFY(inJobs);

    // cross-process JOBS_SERIES counts the remote extraction: a new extraction waits behind it
    const QString localInput = writeFile(QStringLiteral("local-queued.pdf"), "%PDF-1.4\n");
    QVERIFY(!localInput.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Local text\n' > \"$3\"\nexit 0\n");
    useFakePath(true);
    qputenv("DOLPHIN_NG_JOBS_SERIES", "1");
    ngSettingsInvalidate();
    bool localCalled = false;
    QString localOutput, localError;
    QObject localContext;
    QVERIFY(ngStartPdfTextExtraction(localInput, &localContext, [&](const QString &out, const QString &err) {
        localCalled = true;
        localOutput = out;
        localError = err;
    }));
    QVERIFY(!localCalled);
    const QUrl localUrl = QUrl::fromLocalFile(localInput);
    bool localQueued = false;
    for (const NgActivity::Job &job : NgActivity::self()->jobs()) {
        localQueued = localQueued || (job.url == localUrl && job.queued);
    }
    QVERIFY(localQueued);

    // stopping it asks the owning Dolphin task to cancel; the worker PID is never signaled directly
    NgActivity::self()->cancel(url);
    const QStringList requests = QDir(runtime).entryList({QStringLiteral("dolphin-ng-cancel-%1-77-*").arg(ownerPid)}, QDir::Files);
    QCOMPARE(requests.size(), 1);
    QFile request(runtime + QLatin1Char('/') + requests.constFirst());
    QVERIFY(request.open(QIODevice::ReadOnly));
    const QStringList requestFields = QString::fromUtf8(request.readAll()).trimmed().split(QLatin1Char('\t'));
    request.close();
    QCOMPARE(requestFields, QStringList({QStringLiteral("cancel"), QString::number(ownerPid), QStringLiteral("77"), QStringLiteral("remote-nonce-77")}));
    (void)QTest::qWaitFor([] { return false; }, 150); // let the event loop run while asserting the state stays
    QCOMPARE(worker.state(), QProcess::Running);
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(!localCalled);
    QVERIFY(NgActivity::self()->history(10).isEmpty());
    QVERIFY(QFile::remove(request.fileName()));
    QVERIFY(QFile::remove(stateFile));
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 4000);
    QTRY_VERIFY_WITH_TIMEOUT(localCalled, 5000);
    QVERIFY2(localError.isEmpty(), qPrintable(localError));
    QVERIFY(!localOutput.isEmpty());
    bool remoteHistory = false;
    for (const NgActivity::Done &done : NgActivity::self()->history(20)) {
        remoteHistory = remoteHistory || done.url == url;
    }
    QVERIFY(!remoteHistory);
    QVERIFY(!NgActivity::self()->contains(localUrl));
    stopProcess(worker);
    stopProcess(owner);
}

void NgPdfTextTest::legacyRemotePdfRecordNeverSignalsWorker()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QVERIFY(QDir().mkpath(runtime));
    QProcess owner;
    owner.start(QStringLiteral("sleep"), {QStringLiteral("20")});
    QVERIFY(owner.waitForStarted(2000));
    const qint64 ownerPid = owner.processId();
    QProcess worker;
    worker.start(QStringLiteral("sleep"), {QStringLiteral("20")});
    QVERIFY(worker.waitForStarted(2000));
    const qint64 workerPid = worker.processId();
    const QUrl url = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("old-remote.pdf")));
    const QString stateFile = runtime + QStringLiteral("/dolphin-ng-activity-%1").arg(ownerPid);
    QFile file(stateFile);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    // an older 8-field record: no nonce, no explicit request id
    const QStringList fields{QStringLiteral("pdf"),
                             QString::number(ownerPid),
                             QString::number(workerPid),
                             QStringLiteral("pdf-%1-77").arg(ownerPid),
                             url.toString(),
                             QStringLiteral("Old remote extraction…"),
                             QStringLiteral("pdftotext"),
                             QString::number(QDateTime::currentMSecsSinceEpoch() - 1000)};
    const QByteArray line = fields.join(QLatin1Char('\t')).toUtf8() + '\n';
    QCOMPARE(file.write(line), line.size());
    file.close();

    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 4000);
    NgActivity::self()->cancel(url);
    (void)QTest::qWaitFor([] { return false; }, 200); // let the event loop run while asserting the state stays
    QCOMPARE(worker.state(), QProcess::Running); // no raw SIGTERM to the recorded parser PID
    const QStringList requests = QDir(runtime).entryList({QStringLiteral("dolphin-ng-cancel-%1-*").arg(ownerPid)}, QDir::Files);
    QVERIFY(requests.isEmpty());
    QVERIFY(QFile::remove(stateFile));
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 4000);
    for (QProcess *process : {&worker, &owner}) {
        process->terminate();
        if (!process->waitForFinished(2000)) {
            process->kill();
            process->waitForFinished(1000);
        }
    }
}

void NgPdfTextTest::remoteCancelMatchesNonceAndRequestId()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QVERIFY(QDir().mkpath(runtime));
    const QString input = writeFile(QStringLiteral("nonce-target.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nsleep 5\nprintf late > \"$3\"\nexit 0\n");
    useFakePath(true);
    bool called = false;
    QObject context;
    QString output, error;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString stateFile = runtime + QStringLiteral("/dolphin-ng-activity-%1").arg(QCoreApplication::applicationPid());
    QString nonce;
    quint64 requestId = 0;
    auto readOwnRecord = [&] {
        QFile file(stateFile);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        for (const QString &line : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QStringList f = line.split(QLatin1Char('\t'));
            if (f.size() >= 10 && f.at(0) == QLatin1String("pdf") && f.at(4) == url.toString()) {
                nonce = f.at(8);
                requestId = f.at(9).toULongLong();
                return !nonce.isEmpty() && requestId > 0;
            }
        }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(readOwnRecord(), 4000);
    auto requestFile = [&](const QString &name, quint64 id, const QString &sentNonce) -> QString {
        const QString path = runtime + QStringLiteral("/dolphin-ng-cancel-test-") + name;
        const QString temp = runtime + QStringLiteral("/dolphin-ng-cancelreq-test-") + name;
        QFile::remove(path);
        QFile::remove(temp);
        QFile file(temp);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            return QString();
        }
        const QByteArray line = QStringList{QStringLiteral("cancel"), QString::number(QCoreApplication::applicationPid()), QString::number(id), sentNonce}
                                    .join(QLatin1Char('\t'))
                                    .toUtf8()
                                + '\n';
        if (file.write(line) != line.size() || !file.flush()) {
            file.close();
            QFile::remove(temp);
            return QString();
        }
        file.close();
        if (!QFile::rename(temp, path)) {
            QFile::remove(temp);
            return QString();
        }
        return path;
    };
    const QString wrongNonce = requestFile(QStringLiteral("nonce"), requestId, QStringLiteral("not-this-instance"));
    QVERIFY(!wrongNonce.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(wrongNonce), 4000);
    (void)QTest::qWaitFor([] { return false; }, 100); // let the event loop run while asserting the state stays
    QVERIFY(!called);
    QVERIFY(NgActivity::self()->contains(url));
    const QString wrongId = requestFile(QStringLiteral("id"), requestId + 1000, nonce);
    QVERIFY(!wrongId.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(wrongId), 4000);
    (void)QTest::qWaitFor([] { return false; }, 100); // let the event loop run while asserting the state stays
    QVERIFY(!called);
    QVERIFY(NgActivity::self()->contains(url));
    const QString matching = requestFile(QStringLiteral("match"), requestId, nonce);
    QVERIFY(!matching.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(called, 4000);
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(matching), 4000);
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("nonce-target.txt"))));
    QVERIFY(!hasTempFilesInSource());
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 4000);
}

void NgPdfTextTest::clearIfIdleKeepsRemotePdfActivity()
{
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QVERIFY(QDir().mkpath(runtime));
    QProcess owner;
    owner.start(QStringLiteral("sleep"), {QStringLiteral("20")});
    QVERIFY(owner.waitForStarted(2000));
    const qint64 ownerPid = owner.processId();
    const QUrl url = QUrl::fromLocalFile(m_dir.filePath(QStringLiteral("remote-kept.pdf")));
    const qint64 started = QDateTime::currentMSecsSinceEpoch() - 3000;
    const QString stateFile = runtime + QStringLiteral("/dolphin-ng-activity-%1").arg(ownerPid);
    QFile file(stateFile);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QStringList fields{QStringLiteral("pdf"),
                             QString::number(ownerPid),
                             QString::number(ownerPid),
                             QStringLiteral("pdf-%1-55").arg(ownerPid),
                             url.toString(),
                             QStringLiteral("Remote extraction"),
                             QStringLiteral("pdftotext"),
                             QString::number(started),
                             QStringLiteral("kept-nonce"),
                             QStringLiteral("55")};
    const QByteArray line = fields.join(QLatin1Char('\t')).toUtf8() + '\n';
    QCOMPARE(file.write(line), line.size());
    file.close();
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 4000);
    bool kioStopped = false;
    const quint64 kioToken = NgActivity::self()->setCanceller(url, [&] {
        kioStopped = true;
    });
    NgActivity::self()->set(url, 25, QStringLiteral("Copying"), kioToken);
    QCOMPARE(NgActivity::self()->entry(url).text, QStringLiteral("Copying"));
    NgActivity::self()->clearCanceller(url, kioToken);
    NgActivity::self()->clearIfIdle(url);
    // the remote owner still owns the activity: KIO completion must not remove its entry or Stop control
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(NgActivity::self()->canCancel(url));
    QCOMPARE(NgActivity::self()->entry(url).text, QStringLiteral("Remote extraction"));
    QCOMPARE(NgActivity::self()->entry(url).startedAt, started);
    QVERIFY(!kioStopped);
    QVERIFY(QFile::remove(stateFile));
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 4000);
    owner.terminate();
    if (!owner.waitForFinished(2000)) {
        owner.kill();
        owner.waitForFinished(1000);
    }
}

void NgPdfTextTest::customQuotedPdftotextProgramPathIsUsed()
{
    const QString tools = m_binDir.filePath(QStringLiteral("my tools"));
    QVERIFY(QDir().mkpath(tools));
    const QString program = tools + QStringLiteral("/pdftotext");
    QFile script(program);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray body = "#!/bin/sh\nprintf 'chosen binary\\n' > \"$3\"\nexit 0\n";
    QCOMPARE(script.write(body), body.size());
    script.close();
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    qputenv("PATH", m_emptyDir.path().toLatin1());

    const QString folder = ngActionsFolder();
    QVERIFY(QDir().mkpath(folder));
    auto writeAction = [&](const QString &name, const QString &command) {
        QFile file(folder + QLatin1Char('/') + name + QStringLiteral(".desktop"));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("[Desktop Entry]\nType=Service\nName=" + name.toUtf8() + "\nIcon=text-plain\nX-NG-Kind=pdf\nX-NG-Command=" + command.toUtf8()
                   + "\n");
        file.close();
    };
    writeAction(QStringLiteral("quoted-path"), QStringLiteral("\"%1\" -layout {file} {name}.txt").arg(program));
    writeAction(QStringLiteral("unquoted-path"), QStringLiteral("%1 -layout {file} {name}.txt").arg(program));
    ngQuickActionsChanged();

    const QString input = writeFile(QStringLiteral("custom-path.pdf"), "%PDF-1.4\n");
    const QList<NgQuickAction> actions = ngQuickActionsFor(input, QStringLiteral("application/pdf"));
    NgQuickAction quoted, unquoted;
    bool foundQuoted = false, foundUnquoted = false;
    for (const NgQuickAction &action : actions) {
        if (action.id == QLatin1String("custom:quoted-path")) {
            quoted = action;
            foundQuoted = true;
        } else if (action.id == QLatin1String("custom:unquoted-path")) {
            unquoted = action;
            foundUnquoted = true;
        }
    }
    QVERIFY(foundQuoted);
    QVERIFY(foundUnquoted);
    QCOMPARE(quoted.program, QStringLiteral("@pdf-text"));
    QCOMPARE(quoted.pdfProgram, program);
    QVERIFY(unquoted.program != QLatin1String("@pdf-text")); // an unquoted path with spaces is the shell's old command
    QCOMPARE(quoted.pdfArguments, QStringList{QStringLiteral("-layout")});
    QCOMPARE(quoted.pdfOutputName, QStringLiteral("custom-path.txt"));
    QVERIFY(quoted.pdfArgumentsExplicit);
    QVERIFY(quoted.pdfError.isEmpty());

    bool called = false;
    QString output, error, startupError;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }, &startupError, quoted.pdfProgram, quoted.pdfArguments, quoted.pdfOutputName, quoted.pdfArgumentsExplicit));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(startupError.isEmpty(), qPrintable(startupError));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!output.isEmpty());
    QCOMPARE(readAll(output), QByteArray("chosen binary\n"));
}


void NgPdfTextTest::customPdfOptionsAndOutputArePreserved()
{
    const QString input = writeFile(QStringLiteral("options-source.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    const QString marker = m_dir.filePath(QStringLiteral("options-argv.txt"));
    const QByteArray script = "#!/bin/sh\n"
                              "printf '%s\\n' \"$@\" > '"
                              + QFile::encodeName(marker)
                              + "'\n"
                                "for a in \"$@\"; do last=\"$a\"; done\n"
                                "printf 'Selected pages text\\n' > \"$last\"\n"
                                "exit 0\n";
    makeFakePdftotext(script);
    useFakePath(true);
    writePdfAction(QStringLiteral("page-range"), QStringLiteral("pdftotext -f 1 -l 2 {file} {name}-p.txt"));
    ngQuickActionsChanged();

    const QList<NgQuickAction> actions = ngQuickActionsFor(input, QStringLiteral("application/pdf"));
    NgQuickAction action;
    bool found = false;
    for (const NgQuickAction &candidate : actions) {
        if (candidate.id == QLatin1String("custom:page-range")) {
            action = candidate;
            found = true;
        }
    }
    QVERIFY(found);
    QCOMPARE(action.program, QStringLiteral("@pdf-text"));
    QCOMPARE(action.pdfArguments, QStringList({QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"), QStringLiteral("2")}));
    QVERIFY(action.pdfArgumentsExplicit);
    QCOMPARE(action.pdfOutputName, QStringLiteral("options-source-p.txt"));
    QVERIFY(action.pdfError.isEmpty());

    bool called = false;
    QString output, error, startupError;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }, &startupError, action.pdfProgram, action.pdfArguments, action.pdfOutputName, action.pdfArgumentsExplicit));
    QVERIFY2(startupError.isEmpty(), qPrintable(startupError));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(output, m_dir.filePath(QStringLiteral("options-source-p.txt")));
    QCOMPARE(readAll(output), QByteArray("Selected pages text\n"));
    const QStringList argv = QString::fromUtf8(readAll(marker)).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(argv, QStringList({QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"), QStringLiteral("2"), input, argv.value(5)}));
    QVERIFY(argv.value(5).startsWith(QDir::tempPath() + QStringLiteral("/dolphin-ng-pdftotext-")));
    QVERIFY(!hasTempFilesInSource());
}

void NgPdfTextTest::unsupportedCustomPdfCommandReportsVisibleError()
{
    const QString input = m_dir.filePath(QStringLiteral("unsupported.pdf"));
    writePdfAction(QStringLiteral("bad-option"), QStringLiteral("pdftotext --unknown {file} {name}.txt"));
    writePdfAction(QStringLiteral("outside-folder"), QStringLiteral("pdftotext -layout {file} {dir}/../escaped.txt"));
    writePdfAction(QStringLiteral("two-outputs"), QStringLiteral("pdftotext -layout {file} {name}.txt other.txt"));
    writePdfAction(QStringLiteral("missing-input"), QStringLiteral("pdftotext -layout {name}.txt"));
    ngQuickActionsChanged();

    const QList<NgQuickAction> actions = ngQuickActionsFor(input, QStringLiteral("application/pdf"));
    const QStringList rejected{QStringLiteral("bad-option"), QStringLiteral("outside-folder"), QStringLiteral("two-outputs"),
                               QStringLiteral("missing-input")};
    QStringList seen;
    for (const NgQuickAction &action : actions) {
        if (!action.id.startsWith(QLatin1String("custom:"))) {
            continue;
        }
        const QString name = action.id.mid(7);
        if (!rejected.contains(name)) {
            continue;
        }
        seen.append(name);
        QCOMPARE(action.program, QStringLiteral("@pdf-text"));
        QVERIFY(!action.pdfError.isEmpty());
        QVERIFY(action.pdfError.contains(action.label)); // names the action in the visible error
        QVERIFY(!action.pdfArgumentsExplicit);
        QVERIFY(action.pdfOutputName.isEmpty());
    }
    QCOMPARE(seen.size(), rejected.size());
    // identities keep the rejected action's error, so a menu fixed on press cannot run another action instead
    NgQuickAction first, second;
    for (const NgQuickAction &action : actions) {
        if (action.id == QLatin1String("custom:bad-option")) {
            first = action;
        } else if (action.id == QLatin1String("custom:missing-input")) {
            second = action;
        }
    }
    QVERIFY(ngQuickActionIdentity(first) != ngQuickActionIdentity(second));
}

void NgPdfTextTest::customPdftotextPathExpandsHomeByShellQuoting()
{
    const QString home = m_dir.filePath(QStringLiteral("fake-home"));
    QVERIFY(QDir().mkpath(home + QStringLiteral("/bin")));
    const QString program = home + QStringLiteral("/bin/pdftotext");
    QFile script(program);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    const QByteArray body = "#!/bin/sh\nprintf 'home resolved\\n' > \"$3\"\nexit 0\n";
    QCOMPARE(script.write(body), body.size());
    script.close();
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    qputenv("HOME", home.toUtf8());
    qputenv("PATH", m_emptyDir.path().toLatin1());
    ngQuickActionsChanged();

    struct Case {
        const char *name;
        QString token;
        QString expected;
        bool resolves;
    };
    const QList<Case> cases{
        {"tilde-unquoted", QStringLiteral("~/bin/pdftotext"), program, true},
        {"home-unquoted", QStringLiteral("$HOME/bin/pdftotext"), program, true},
        {"home-braced-unquoted", QStringLiteral("${HOME}/bin/pdftotext"), program, true},
        {"home-double-quoted", QStringLiteral("\"$HOME/bin/pdftotext\""), program, true},
        {"tilde-double-quoted", QStringLiteral("\"~/bin/pdftotext\""), QStringLiteral("~/bin/pdftotext"), false},
        {"home-single-quoted", QStringLiteral("'$HOME/bin/pdftotext'"), QStringLiteral("$HOME/bin/pdftotext"), false},
    };
    for (int i = 0; i < cases.size(); ++i) {
        const Case &testCase = cases.at(i);
        const QString name = QString::fromLatin1(testCase.name);
        const QString input = writeFile(QStringLiteral("home-case-%1.pdf").arg(i), "%PDF-1.4\n");
        QVERIFY(!input.isEmpty());
        writePdfAction(name, testCase.token + QStringLiteral(" -layout {file} {name}.txt"));
        ngQuickActionsChanged();

        const QList<NgQuickAction> actions = ngQuickActionsFor(input, QStringLiteral("application/pdf"));
        NgQuickAction action;
        bool found = false;
        for (const NgQuickAction &candidate : actions) {
            if (candidate.id == QStringLiteral("custom:") + name) {
                action = candidate;
                found = true;
            }
        }
        QVERIFY(found);
        QCOMPARE(action.program, QStringLiteral("@pdf-text"));
        QVERIFY2(action.pdfError.isEmpty(), qPrintable(action.pdfError));
        QCOMPARE(action.pdfProgram, testCase.expected);
        QVERIFY(action.pdfArgumentsExplicit);
        QCOMPARE(action.pdfArguments, QStringList{QStringLiteral("-layout")});
        QCOMPARE(action.pdfOutputName, QStringLiteral("home-case-%1.txt").arg(i));

        bool called = false;
        QString output, error, startupError;
        QObject context;
        const bool started = ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
            called = true;
            output = out;
            error = err;
        }, &startupError, action.pdfProgram, action.pdfArguments, action.pdfOutputName, action.pdfArgumentsExplicit);
        if (testCase.resolves) {
            QVERIFY2(started, qPrintable(startupError));
            QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QCOMPARE(readAll(output), QByteArray("home resolved\n"));
        } else {
            QVERIFY(!started);
            QVERIFY(!startupError.isEmpty());
            QVERIFY(!called);
            QVERIFY(output.isEmpty());
        }
    }
}

void NgPdfTextTest::stopDuringPublicationWaitsForPublisherAck()
{
    qputenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS", "900");
    const QString input = writeFile(QStringLiteral("ack-wait.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString published = m_dir.filePath(QStringLiteral("ack-wait.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(published), 4000); // publisher linked the output and is waiting before its ack
    const QString beforeStop = NgActivity::self()->entry(url).text;
    NgActivity::self()->cancel(url);
    (void)QTest::qWaitFor([] { return false; }, 150); // let the event loop run while asserting the state stays
    QVERIFY(!called); // the job/entry must wait for the publisher's acknowledgement
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(NgActivity::self()->canCancel(url));
    QVERIFY(NgActivity::self()->entry(url).text != beforeStop);
    QTRY_VERIFY_WITH_TIMEOUT(called, 6000);
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(published));
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::stopDuringPublicationPreservesReplacementDestination()
{
    qputenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS", "900");
    const QString input = writeFile(QStringLiteral("ack-replace.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString published = m_dir.filePath(QStringLiteral("ack-replace.txt"));
    const QString moved = m_dir.filePath(QStringLiteral("ack-replace-original.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(published), 4000);
    QVERIFY(QFile::rename(published, moved));
    const QByteArray replacement = "replacement text";
    const QString replaced = writeFile(QStringLiteral("ack-replace.txt"), replacement);
    QVERIFY(!replaced.isEmpty());
    NgActivity::self()->cancel(url);
    QTRY_VERIFY_WITH_TIMEOUT(called, 6000);
    QVERIFY(error.isEmpty());
    QVERIFY(output.isEmpty());
    QCOMPARE(readAll(replaced), replacement); // never delete the replacement destination
    QCOMPARE(readAll(moved), QByteArray("Extracted text\n"));
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::publicationFailsWithoutDeletingReplacementDestination()
{
    qputenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS", "700");
    const QString input = writeFile(QStringLiteral("final-race.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString published = m_dir.filePath(QStringLiteral("final-race.txt"));
    const QString moved = m_dir.filePath(QStringLiteral("final-race-owned.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(published), 4000);
    QVERIFY(QFile::rename(published, moved));
    const QByteArray replacement = "someone else's file";
    const QString replaced = writeFile(QStringLiteral("final-race.txt"), replacement);
    QVERIFY(!replaced.isEmpty());
    // no Stop: the final identity check inside the publisher must notice the replacement and fail without deleting it
    QTRY_VERIFY_WITH_TIMEOUT(called, 6000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QCOMPARE(readAll(replaced), replacement);
    QCOMPARE(readAll(moved), QByteArray("Extracted text\n"));
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::latePublishedResultStopRollsBackByOwnership()
{
    qputenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_ACK_DELAY_MS", "800");
    const QString input = writeFile(QStringLiteral("late-ack.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString published = m_dir.filePath(QStringLiteral("late-ack.txt"));
    const QString moved = m_dir.filePath(QStringLiteral("late-ack-owned.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(published), 4000); // final identity check passed; result still on its way to owner
    QVERIFY(QFile::rename(published, moved));
    const QByteArray replacement = "not ours";
    const QString replaced = writeFile(QStringLiteral("late-ack.txt"), replacement);
    QVERIFY(!replaced.isEmpty());
    NgActivity::self()->cancel(url);
    (void)QTest::qWaitFor([] { return false; }, 100); // let the event loop run while asserting the state stays
    QVERIFY(!called); // late result still has to acknowledge the Stop
    QVERIFY(NgActivity::self()->contains(url));
    QTRY_VERIFY_WITH_TIMEOUT(called, 6000);
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    // the owner rolled back the late success result through its ownership handle, preserving the replacement
    QCOMPARE(readAll(replaced), replacement);
    QCOMPARE(readAll(moved), QByteArray("Extracted text\n"));
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::timeoutDuringPublicationRollsBackOutput()
{
    qputenv("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS", "700");
    qputenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS", "1500");
    const QString input = writeFile(QStringLiteral("timeout-publish.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString published = m_dir.filePath(QStringLiteral("timeout-publish.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(published), 4000);
    (void)QTest::qWaitFor([] { return false; }, 800); // timeout has fired during the publisher delay, but the publisher has not acknowledged yet
    QVERIFY(!called);
    QVERIFY(NgActivity::self()->contains(url));
    QTRY_VERIFY_WITH_TIMEOUT(called, 6000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!QFileInfo::exists(published));
    QVERIFY(!hasTempFilesInSource());
    QVERIFY(!NgActivity::self()->contains(url));
}

void NgPdfTextTest::contextDestroyedDuringPublicationAwaitsAck()
{
    qputenv("DOLPHIN_NG_PDFTOTEXT_PUBLISH_DELAY_MS", "900");
    const QString input = writeFile(QStringLiteral("context-publish.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    makeFakePdftotext("#!/bin/sh\nprintf 'Extracted text\\n' > \"$3\"\nexit 0\n");
    useFakePath(true);

    bool called = false;
    QString output, error;
    QObject *context = makeContext();
    QVERIFY(ngStartPdfTextExtraction(input, context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    const QString published = m_dir.filePath(QStringLiteral("context-publish.txt"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(published), 4000);
    delete context;
    (void)QTest::qWaitFor([] { return false; }, 150); // let the event loop run while asserting the state stays
    QVERIFY(!called);
    QVERIFY(NgActivity::self()->contains(url)); // still publishing: job/entry stays until acknowledged
    QTRY_VERIFY_WITH_TIMEOUT(!NgActivity::self()->contains(url), 6000);
    QVERIFY(!called);
    QVERIFY(output.isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(published));
    QVERIFY(!hasTempFilesInSource());
}

QTEST_GUILESS_MAIN(NgPdfTextTest)

#include "ngpdftexttest.moc"
