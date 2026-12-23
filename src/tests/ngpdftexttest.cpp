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
    void queuedStopRemovesExactRequest();
    void publishesPdfTaskToCrossProcessRegistry();
    void loadsRemotePdfRecordWithoutHistory();
    void customQuotedPdftotextProgramPathIsUsed();

private:
    void makeFakePdftotext(const QByteArray &script);
    void useFakePath(bool addFakeBin, const QString &extra = QString());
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
};

void NgPdfTextTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QVERIFY(m_binDir.isValid());
    QVERIFY(m_emptyDir.isValid());
    QVERIFY(m_configDir.isValid());
    m_oldPath = qgetenv("PATH");
    qputenv("XDG_CONFIG_HOME", m_configDir.path().toUtf8());
}

void NgPdfTextTest::init()
{
    qputenv("PATH", m_oldPath);
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS");
}

void NgPdfTextTest::cleanup()
{
    qputenv("PATH", m_oldPath);
    qunsetenv("DOLPHIN_NG_PDFTOTEXT_TIMEOUT_MS");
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
        if (name.startsWith(QLatin1String("ng-pdftotext-")) || name.startsWith(QLatin1String("dolphin-ng-pdftotext-"))) {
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
                && action.pdfProgram == QStringLiteral("/opt/my tools/pdftotext");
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
            foundCustom = action.program == QLatin1String("@pdf-text") && action.arguments.isEmpty() && action.pdfProgram.isEmpty();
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
    QString error;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &, const QString &err) {
        called = true;
        error = err;
    }));
    const QUrl url = QUrl::fromLocalFile(input);
    QTRY_VERIFY_WITH_TIMEOUT(NgActivity::self()->contains(url), 2000);
    bool kioStopped = false;
    const quint64 kioToken = NgActivity::self()->setCanceller(url, [&] {
        kioStopped = true;
    });
    NgActivity::self()->cancel(url); // the file row's stop button
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(error.isEmpty());
    QVERIFY(!kioStopped);
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("stop-shared (text).txt"))));
    QVERIFY(NgActivity::self()->canCancel(url)); // the KIO canceller is still registered
    NgActivity::self()->clearCanceller(url, kioToken);
    NgActivity::self()->clearIfIdle(url);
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
                             QString::number(started)};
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
    makeFakePdftotext("#!/bin/sh\nprintf 'Local text\\n' > \"$3\"\nexit 0\n");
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

    // stopping it stops the worker, but the record stays until its owner finishes: no history written here
    NgActivity::self()->cancel(url);
    QTRY_VERIFY_WITH_TIMEOUT(worker.state() == QProcess::NotRunning, 3000);
    QVERIFY(NgActivity::self()->contains(url));
    QVERIFY(!localCalled);
    QVERIFY(NgActivity::self()->history(10).isEmpty());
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

    bool called = false;
    QString output, error, startupError;
    QObject context;
    QVERIFY(ngStartPdfTextExtraction(input, &context, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }, &startupError, quoted.pdfProgram));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(startupError.isEmpty(), qPrintable(startupError));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!output.isEmpty());
    QCOMPARE(readAll(output), QByteArray("chosen binary\n"));
}

QTEST_GUILESS_MAIN(NgPdfTextTest)

#include "ngpdftexttest.moc"
