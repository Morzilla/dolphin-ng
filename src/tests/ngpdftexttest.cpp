/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTest>

/**
 * Dolphin NG extracts a PDF's text with pdftotext. A PDF renamed to .txt must not be overwritten by the output
 * file, an existing destination must not be replaced, and a failed extraction must not publish a partial result.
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
    void extractsPdfNamedTxtWithoutTouchingSource();
    void doesNotOverwriteExistingDestination();
    void failureLeavesNoOutputAndCleansTemp();
    void missingProgramReturnsFalse();

private:
    void makeFakePdftotext(const QByteArray &script);
    void useFakePath(bool addFakeBin, const QString &extra = QString());
    QString writeFile(const QString &name, const QByteArray &contents) const;
    QStringList entries() const;
    bool hasTempFiles() const;

    QTemporaryDir m_dir;
    QTemporaryDir m_binDir;
    QTemporaryDir m_emptyDir;
    QByteArray m_oldPath;
};

void NgPdfTextTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QVERIFY(m_binDir.isValid());
    QVERIFY(m_emptyDir.isValid());
    m_oldPath = qgetenv("PATH");
}

void NgPdfTextTest::init()
{
    qputenv("PATH", m_oldPath);
}

void NgPdfTextTest::cleanup()
{
    qputenv("PATH", m_oldPath);
    const QStringList names = entries();
    for (const QString &name : names) {
        QFile::remove(m_dir.filePath(name));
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

bool NgPdfTextTest::hasTempFiles() const
{
    for (const QString &name : entries()) {
        if (name.startsWith(QLatin1String("ng-pdftotext-"))) {
            return true;
        }
    }
    return false;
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

    QFile keep(existing);
    QVERIFY(keep.open(QIODevice::ReadOnly));
    QCOMPARE(keep.readAll(), QByteArray("keep me"));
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
    QVERIFY(ngStartPdfTextExtraction(input, this, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(!output.isEmpty());
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("doc.txt"));
    QFile out(output);
    QVERIFY(out.open(QIODevice::ReadOnly));
    QCOMPARE(out.readAll(), QByteArray("Extracted text\n"));
    out.close();
    QFile in(input);
    QVERIFY(in.open(QIODevice::ReadOnly));
    QCOMPARE(in.readAll(), pdf);
    QVERIFY(!hasTempFiles());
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
    QVERIFY(ngStartPdfTextExtraction(input, this, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));

    QFile in(input);
    QVERIFY(in.open(QIODevice::ReadOnly));
    QCOMPARE(in.readAll(), pdf); // the source PDF is byte-for-byte intact
    QVERIFY(!hasTempFiles());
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
    QVERIFY(ngStartPdfTextExtraction(input, this, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(QFileInfo(output).fileName(), QStringLiteral("report (text).txt"));
    QFile keep(existing);
    QVERIFY(keep.open(QIODevice::ReadOnly));
    QCOMPARE(keep.readAll(), QByteArray("user notes"));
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
    QVERIFY(ngStartPdfTextExtraction(input, this, [&](const QString &out, const QString &err) {
        called = true;
        output = out;
        error = err;
    }));
    QTRY_VERIFY_WITH_TIMEOUT(called, 5000);
    QVERIFY(!error.isEmpty());
    QVERIFY(output.isEmpty());
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("broken (text).txt"))));
    QVERIFY(!hasTempFiles());
    QFile in(input);
    QVERIFY(in.open(QIODevice::ReadOnly));
    QCOMPARE(in.readAll(), pdf);
}

void NgPdfTextTest::missingProgramReturnsFalse()
{
    const QString input = writeFile(QStringLiteral("doc.pdf"), "%PDF-1.4\n");
    QVERIFY(!input.isEmpty());
    qputenv("PATH", m_emptyDir.path().toLatin1());
    QVERIFY(!ngStartPdfTextExtraction(input, this, [](const QString &, const QString &) { }));
    QVERIFY(!hasTempFiles());
}

QTEST_GUILESS_MAIN(NgPdfTextTest)

#include "ngpdftexttest.moc"
