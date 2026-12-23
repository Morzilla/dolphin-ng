/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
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
            found = action.program == QLatin1String("@pdf-text") && action.arguments.isEmpty();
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
            foundCustom = action.program == QLatin1String("@pdf-text") && action.arguments.isEmpty();
        }
    }
    QVERIFY(foundBuiltin);
    QVERIFY(foundCustom); // copied template is routed through the safe extraction worker, not a shell command
}

QTEST_GUILESS_MAIN(NgPdfTextTest)

#include "ngpdftexttest.moc"
