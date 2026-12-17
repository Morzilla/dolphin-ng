/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/private/ngfacts.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

/**
 * Dolphin NG reads the type a local file's contents tell in the background, so that a name that hides the type (a
 * PDF saved as .txt) does not decide what the file is. The read happens once for each version of the file.
 */
class NgContentTypeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void unknownUntilAsked();
    void pdfNamedTxt();
    void plainTextStaysText();
    void noExtension();
    void cachedForTheSameVersion();
    void readAgainWhenChanged();

private:
    QString makeFile(const QString &name, const QByteArray &contents);
    static QString contentType(const QFileInfo &file);
    void waitFor(const QString &path, const QFileInfo &file);

    QTemporaryDir m_dir;
};

void NgContentTypeTest::init()
{
    QVERIFY(m_dir.isValid());
}

void NgContentTypeTest::cleanup()
{
    const QStringList names = QDir(m_dir.path()).entryList(QDir::Files);
    for (const QString &name : names) {
        QFile::remove(m_dir.filePath(name));
    }
}

QString NgContentTypeTest::makeFile(const QString &name, const QByteArray &contents)
{
    const QString path = m_dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return QString();
    }
    file.write(contents);
    file.close();
    return path;
}

QString NgContentTypeTest::contentType(const QFileInfo &file)
{
    return NgContentType::instance()->known(file.filePath(), file.lastModified().toSecsSinceEpoch(), file.size());
}

void NgContentTypeTest::waitFor(const QString &path, const QFileInfo &file)
{
    NgContentType::instance()->request(path, file.lastModified().toSecsSinceEpoch(), file.size());
    QTRY_VERIFY_WITH_TIMEOUT(!contentType(file).isEmpty(), 10000);
}

void NgContentTypeTest::unknownUntilAsked()
{
    const QString path = makeFile(QStringLiteral("report.txt"), "%PDF-1.7\n%not really text\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    QVERIFY(contentType(file).isEmpty());
}

void NgContentTypeTest::pdfNamedTxt()
{
    // the case that started it: a PDF named .txt
    const QString path = makeFile(QStringLiteral("Trofimov_2026.txt"), "%PDF-1.7\n1 0 obj\n<< /Type /Catalog >>\nendobj\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("application/pdf"));
}

void NgContentTypeTest::plainTextStaysText()
{
    const QString path = makeFile(QStringLiteral("notes.txt"), "just some words\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("text/plain"));
}

void NgContentTypeTest::noExtension()
{
    const QString path = makeFile(QStringLiteral("screenshot"), "\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x06\x00\x00\x00");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("image/png"));
}

void NgContentTypeTest::cachedForTheSameVersion()
{
    const QString path = makeFile(QStringLiteral("cached.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    waitFor(path, file);
    const QString first = contentType(file);
    QCOMPARE(first, QStringLiteral("application/pdf"));

    // asking again (as every layout does) answers at once and never reads the file again
    NgContentType::instance()->request(path, file.lastModified().toSecsSinceEpoch(), file.size());
    QCOMPARE(contentType(file), first);
}

void NgContentTypeTest::readAgainWhenChanged()
{
    const QString path = makeFile(QStringLiteral("changing.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!path.isEmpty());
    QFileInfo file(path);
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("application/pdf"));

    // another file, another size: the old answer no longer holds
    QFile file2(path);
    QVERIFY(file2.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file2.write("just words now, and more of them than before\n");
    file2.close();
    QFileInfo changed(path);
    QVERIFY(changed.size() != file.size());
    waitFor(path, changed);
    QCOMPARE(contentType(changed), QStringLiteral("text/plain"));
}

QTEST_GUILESS_MAIN(NgContentTypeTest)

#include "ngcontenttypetest.moc"