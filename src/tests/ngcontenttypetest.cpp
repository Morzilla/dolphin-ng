/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"
#include "kitemviews/private/ngfacts.h"

#include <KFileItem>
#include <KIO/UDSEntry>

#include <QSignalSpy>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#include <unistd.h>
#endif

/**
 * Dolphin NG reads the type a local file's contents tell in the background, so that a name that hides the type (a
 * PDF saved as .txt) does not decide what the file is. The read happens once for each version of the file, is
 * bounded to a head of the file, and drops answers whose version or request was replaced.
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
    void forgottenWhenTheDateStays();
    void readAgainWhenOnlyTheMillisecondChanges();
    void staleResultDroppedOnNewVersion();
    void wrongVersionNotPublished();
    void coarseListingTimestampStillClassified();
    void failedReadsStopAfterRetryLimit();
    void forgetCancelsPendingRead();
    void forgetRequestsRetry();
    void symlinkToRegularFileIsRead();
    void nonRegularDoesNotBlockThePool();
    void factsNonRegularDoesNotBlockThePool();
    void factsForgottenForReRead();
    void factsForgetCancelsPendingRead();
    void factsAttributesChangedCancelsRead();
    void factsCachedPerMime();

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
    qunsetenv("DOLPHIN_NG_TEST_CONTENT_RETRY_MS");
    const QStringList names = QDir(m_dir.path()).entryList(QDir::Files | QDir::System | QDir::NoDotAndDotDot);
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
    return NgContentType::instance()->known(file.filePath(), file.lastModified().toMSecsSinceEpoch(), file.size());
}

void NgContentTypeTest::waitFor(const QString &path, const QFileInfo &file)
{
    NgContentType::instance()->request(path, file.lastModified().toMSecsSinceEpoch(), file.size());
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
    QSignalSpy foundSpy(NgContentType::instance(), &NgContentType::found);
    QVERIFY(foundSpy.isValid());
    NgContentType::instance()->request(path, file.lastModified().toMSecsSinceEpoch(), file.size());
    QCOMPARE(contentType(file), first);
    QVERIFY(!foundSpy.wait(200));
    QCOMPARE(foundSpy.count(), 0);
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

void NgContentTypeTest::forgottenWhenTheDateStays()
{
    const QString path = makeFile(QStringLiteral("same.txt"), "%PDF-1.4\n");
    QVERIFY(!path.isEmpty());
    QFileInfo file(path);
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("application/pdf"));

    // the file is written again with other contents of the same size, and its date is put back: nothing in the key
    // can tell the two versions apart
    const QDateTime when = file.lastModified();
    QFile rewrite(path);
    QVERIFY(rewrite.open(QIODevice::WriteOnly | QIODevice::Truncate));
    rewrite.write(QByteArray(int(file.size()), 'x'));
    QVERIFY(rewrite.flush());
    QVERIFY(rewrite.setFileTime(when, QFileDevice::FileModificationTime));
    rewrite.close();

    QFileInfo same(path);
    QCOMPARE(same.size(), file.size());
    QCOMPARE(same.lastModified().toMSecsSinceEpoch(), when.toMSecsSinceEpoch());
    QCOMPARE(contentType(same), QStringLiteral("application/pdf")); // (still the old answer: the key is the same)

    // what the view does when it hears that the file changed: the answer is forgotten and read again
    NgContentType::instance()->forget(path);
    QVERIFY(contentType(same).isEmpty()); // dropped at once, not only marked stale
    waitFor(path, same);
    QCOMPARE(contentType(same), QStringLiteral("text/plain"));
}

void NgContentTypeTest::readAgainWhenOnlyTheMillisecondChanges()
{
    const QString path = makeFile(QStringLiteral("same-second.txt"), "%PDF-1.4\n");
    QVERIFY(!path.isEmpty());
    QFileInfo initial(path);
    const qint64 second = initial.lastModified().toMSecsSinceEpoch() / 1000 * 1000;
    const QDateTime first = QDateTime::fromMSecsSinceEpoch(second + 100);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.setFileTime(first, QFileDevice::FileModificationTime));
    file.close();
    QFileInfo before(path);
    QCOMPARE(before.lastModified().toMSecsSinceEpoch(), first.toMSecsSinceEpoch());
    waitFor(path, before);
    QCOMPARE(contentType(before), QStringLiteral("application/pdf"));

    // same size, same second, only the millisecond part changes: a key with seconds would call this the same version
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(QByteArray(int(before.size()), 'x'));
    QVERIFY(file.flush());
    const QDateTime secondVersion = first.addMSecs(5);
    QVERIFY(file.setFileTime(secondVersion, QFileDevice::FileModificationTime));
    file.close();
    QFileInfo after(path);
    QCOMPARE(after.size(), before.size());
    QCOMPARE(after.lastModified().toSecsSinceEpoch(), before.lastModified().toSecsSinceEpoch());
    QCOMPARE(after.lastModified().toMSecsSinceEpoch(), secondVersion.toMSecsSinceEpoch());
    waitFor(path, after);
    QCOMPARE(contentType(after), QStringLiteral("text/plain"));
}

void NgContentTypeTest::staleResultDroppedOnNewVersion()
{
    const QString path = makeFile(QStringLiteral("stale.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo first(path);
    NgContentType::instance()->request(path, first.lastModified().toMSecsSinceEpoch(), first.size());

    // the file changes while the first read may still be in flight: the newer version replaces it
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("a different version, plainly text\n");
    file.close();
    const QFileInfo second(path);
    NgContentType::instance()->request(path, second.lastModified().toMSecsSinceEpoch(), second.size());

    QTRY_COMPARE_WITH_TIMEOUT(contentType(second), QStringLiteral("text/plain"), 10000);
    // the old version never reports an answer (its key no longer matches) and cannot overwrite the new one
    QVERIFY(contentType(first).isEmpty());
    QCOMPARE(contentType(second), QStringLiteral("text/plain"));
}

void NgContentTypeTest::wrongVersionNotPublished()
{
    const QString path = makeFile(QStringLiteral("wrong-version.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    const qint64 wrongModified = file.lastModified().toMSecsSinceEpoch() + 1;
    QSignalSpy foundSpy(NgContentType::instance(), &NgContentType::found);
    QVERIFY(foundSpy.isValid());
    NgContentType::instance()->request(path, wrongModified, file.size());
    QTRY_VERIFY_WITH_TIMEOUT(foundSpy.count() >= 1 && foundSpy.last().at(0).toString() == path, 5000);

    // the opened object no longer matches the requested version: the result must not be published under either label
    QVERIFY(contentType(file).isEmpty());
    QVERIFY(NgContentType::instance()->known(path, wrongModified, file.size()).isEmpty());

    // the current version still reads normally afterwards
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("application/pdf"));
}

void NgContentTypeTest::coarseListingTimestampStillClassified()
{
    const QString path = makeFile(QStringLiteral("coarse-timestamp.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!path.isEmpty());
    const qint64 second = 1760000000;
    const QDateTime mtime = QDateTime::fromMSecsSinceEpoch(second * 1000 + 123);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QVERIFY(file.setFileTime(mtime, QFileDevice::FileModificationTime));
    file.close();
    const QFileInfo info(path);
    QCOMPARE(info.lastModified().toMSecsSinceEpoch(), mtime.toMSecsSinceEpoch());

    // a listing without the ns offset (KIO < 6.24 or a worker that does not send it) supplies whole seconds only
    KIO::UDSEntry entry;
    entry.fastInsert(KIO::UDSEntry::UDS_NAME, info.fileName());
    entry.fastInsert(KIO::UDSEntry::UDS_SIZE, info.size());
    entry.fastInsert(KIO::UDSEntry::UDS_MODIFICATION_TIME, info.lastModified().toSecsSinceEpoch());
    entry.fastInsert(KIO::UDSEntry::UDS_FILE_TYPE, 0100000);
    const KFileItem item(entry, QUrl::fromLocalFile(m_dir.path()), false, true);
    const qint64 modified = ngModifiedMs(item);
    QCOMPARE(modified, second * 1000);

    NgContentType::instance()->request(path, modified, info.size());
    QTRY_VERIFY_WITH_TIMEOUT(!NgContentType::instance()->known(path, modified, info.size()).isEmpty(), 5000);
    QCOMPARE(NgContentType::instance()->known(path, modified, info.size()), QStringLiteral("application/pdf"));
}

void NgContentTypeTest::failedReadsStopAfterRetryLimit()
{
    const QString path = makeFile(QStringLiteral("retry-limit.txt"), "%PDF-1.4\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    const qint64 size = file.size();
    const qint64 wrongModified = file.lastModified().toMSecsSinceEpoch() + 1;
    qint64 requestedModified = wrongModified;
    int retries = 0;
    int found = 0;

    qputenv("DOLPHIN_NG_TEST_CONTENT_RETRY_MS", "10");
    QObject context;
    connect(NgContentType::instance(), &NgContentType::found, &context, [&](const QString &foundPath) {
        if (foundPath == path) {
            ++found;
        }
    });
    connect(NgContentType::instance(), &NgContentType::retry, &context, [&](const QString &retriedPath) {
        if (retriedPath == path) {
            ++retries;
            NgContentType::instance()->request(path, requestedModified, size);
        }
    });

    // a version-mismatched read fails until the automatic retries are spent; the unchanged file is not refreshed
    NgContentType::instance()->request(path, wrongModified, size);
    QTRY_VERIFY_WITH_TIMEOUT(retries >= 5 && found >= 6, 5000);
    QVERIFY(!QTest::qWaitFor([&] {
        return retries > 5 || found > 6;
    }, 200));
    QCOMPARE(retries, 5);
    QCOMPARE(found, 6);
    QVERIFY(contentType(file).isEmpty());

    // another version starts with a fresh budget and retries again
    retries = 0;
    found = 0;
    requestedModified = wrongModified + 1;
    NgContentType::instance()->request(path, requestedModified, size);
    QTRY_VERIFY_WITH_TIMEOUT(retries >= 5 && found >= 6, 5000);
    QVERIFY(!QTest::qWaitFor([&] {
        return retries > 5 || found > 6;
    }, 200));
    QCOMPARE(retries, 5);
    QCOMPARE(found, 6);
}

void NgContentTypeTest::forgetCancelsPendingRead()
{
    const QString path = makeFile(QStringLiteral("forget-pending.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    QSignalSpy foundSpy(NgContentType::instance(), &NgContentType::found);
    QVERIFY(foundSpy.isValid());
    NgContentType::instance()->request(path, file.lastModified().toMSecsSinceEpoch(), file.size());
    NgContentType::instance()->forget(path);

    // a late answer from the forgotten read is not stored; asking again reads the current file
    QVERIFY(!foundSpy.wait(200));
    QVERIFY(contentType(file).isEmpty());
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("application/pdf"));
}

void NgContentTypeTest::forgetRequestsRetry()
{
    const QString path = makeFile(QStringLiteral("forget-retry.txt"), "%PDF-1.4\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    QSignalSpy retrySpy(NgContentType::instance(), &NgContentType::retry);
    QVERIFY(retrySpy.isValid());
    NgContentType::instance()->request(path, file.lastModified().toMSecsSinceEpoch(), file.size());
    NgContentType::instance()->forget(path);
    QCOMPARE(retrySpy.count(), 1);
    QCOMPARE(retrySpy.first().at(0).toString(), path);
}

void NgContentTypeTest::symlinkToRegularFileIsRead()
{
#if defined(Q_OS_UNIX)
    const QString target = makeFile(QStringLiteral("target.txt"), "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    QVERIFY(!target.isEmpty());
    const QString linkPath = m_dir.filePath(QStringLiteral("link-to-pdf.txt"));
    QCOMPARE(::symlink(QFile::encodeName(target).constData(), QFile::encodeName(linkPath).constData()), 0);
    const QFileInfo link(linkPath);
    waitFor(linkPath, link);
    // the symlink is followed to its target, and the opened target is what gets validated
    QCOMPARE(contentType(link), QStringLiteral("application/pdf"));
#else
    QSKIP("POSIX symlink regression is Unix-only");
#endif
}

void NgContentTypeTest::nonRegularDoesNotBlockThePool()
{
#if defined(Q_OS_UNIX)
    const QString fifoPath = m_dir.filePath(QStringLiteral("pipe"));
    QCOMPARE(::mkfifo(QFile::encodeName(fifoPath).constData(), 0600), 0);
    const QString linkPath = m_dir.filePath(QStringLiteral("link-to-pipe"));
    QCOMPARE(::symlink(QFile::encodeName(fifoPath).constData(), QFile::encodeName(linkPath).constData()), 0);

    const QFileInfo fifo(fifoPath);
    const QFileInfo link(linkPath);
    NgContentType::instance()->request(fifoPath, fifo.lastModified().toMSecsSinceEpoch(), 0);
    NgContentType::instance()->request(linkPath, link.lastModified().toMSecsSinceEpoch(), 0);

    // non-regular files are opened without blocking, rejected by fstat and skipped; they must not park the workers
    const QString path = makeFile(QStringLiteral("after-pipes.txt"), "%PDF-1.4\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    waitFor(path, file);
    QCOMPARE(contentType(file), QStringLiteral("application/pdf"));
    QVERIFY(contentType(fifo).isEmpty());
    QVERIFY(contentType(link).isEmpty());
#else
    QSKIP("POSIX FIFO/symlink regression is Unix-only");
#endif
}

void NgContentTypeTest::factsNonRegularDoesNotBlockThePool()
{
#if defined(Q_OS_UNIX)
    const QString fifoPath = m_dir.filePath(QStringLiteral("facts-pipe"));
    QCOMPARE(::mkfifo(QFile::encodeName(fifoPath).constData(), 0600), 0);
    const QString linkPath = m_dir.filePath(QStringLiteral("facts-link-to-pipe"));
    QCOMPARE(::symlink(QFile::encodeName(fifoPath).constData(), QFile::encodeName(linkPath).constData()), 0);
    const QString path = makeFile(QStringLiteral("facts-after-pipes.txt"), "some words\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo fifo(fifoPath);
    const QFileInfo link(linkPath);
    const QFileInfo file(path);
    bool readyForFile = false;
    QObject context;
    connect(NgFacts::instance(), &NgFacts::ready, &context, [&](const QString &readyPath) {
        if (readyPath == path) {
            readyForFile = true;
        }
    });

    QVERIFY(!NgFacts::instance()->facts(fifoPath, QString(), false, fifo.lastModified().toMSecsSinceEpoch(), 0));
    QVERIFY(!NgFacts::instance()->facts(linkPath, QString(), false, link.lastModified().toMSecsSinceEpoch(), 0));
    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, file.lastModified().toMSecsSinceEpoch(), file.size()));

    // the FIFO and its symlink are rejected without parking a worker; the regular file behind them is read
    QTRY_VERIFY_WITH_TIMEOUT(readyForFile, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, file.lastModified().toMSecsSinceEpoch(), file.size()));
#else
    QSKIP("POSIX FIFO/symlink regression is Unix-only");
#endif
}

void NgContentTypeTest::factsForgottenForReRead()
{
    const QString path = makeFile(QStringLiteral("facts.txt"), "some words\n");
    QVERIFY(!path.isEmpty());
    QFileInfo file(path);
    const qint64 modified = file.lastModified().toMSecsSinceEpoch();
    QSignalSpy readySpy(NgFacts::instance(), &NgFacts::ready);
    QVERIFY(readySpy.isValid());

    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1 && readySpy.last().at(0).toString() == path, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));

    // a refresh forgets the path and every MIME read for it, so the next ask reads again
    NgFacts::instance()->forget(path);
    readySpy.clear();
    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1 && readySpy.last().at(0).toString() == path, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
}

void NgContentTypeTest::factsForgetCancelsPendingRead()
{
    const QString path = makeFile(QStringLiteral("facts-pending.txt"), "some words to count\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    const qint64 modified = file.lastModified().toMSecsSinceEpoch();
    QSignalSpy readySpy(NgFacts::instance(), &NgFacts::ready);
    QVERIFY(readySpy.isValid());

    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    // the file changed before the read finished: the old answer is cancelled and a new read serves the next ask
    NgFacts::instance()->forget(path);
    readySpy.clear();
    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1 && readySpy.last().at(0).toString() == path, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
}

void NgContentTypeTest::factsAttributesChangedCancelsRead()
{
    const QString path = makeFile(QStringLiteral("facts-attrs.txt"), "some words\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    const qint64 modified = file.lastModified().toMSecsSinceEpoch();
    QSignalSpy readySpy(NgFacts::instance(), &NgFacts::ready);
    QVERIFY(readySpy.isValid());

    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    // attributes changed while a read may be in flight: every variant is cancelled and the next ask reads again
    NgFacts::instance()->attributesChanged(path);
    readySpy.clear();
    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1 && readySpy.last().at(0).toString() == path, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
}

void NgContentTypeTest::factsCachedPerMime()
{
    // B10 evidence: the facts cache is keyed by path and the type they are read as. Two different labels for the
    // same version are kept side by side (each is read once, and neither evicts the other), because a content type
    // and the name's can read different facts from the same file (text vs. pages, for example).
    const QString path = makeFile(QStringLiteral("per-mime.txt"), "some words to count\n");
    QVERIFY(!path.isEmpty());
    const QFileInfo file(path);
    const qint64 modified = file.lastModified().toMSecsSinceEpoch();
    QSignalSpy readySpy(NgFacts::instance(), &NgFacts::ready);
    QVERIFY(readySpy.isValid());

    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1 && readySpy.last().at(0).toString() == path, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));

    // asking the same label again is a cache hit (no second read)
    readySpy.clear();
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("text/plain"), false, modified, file.size()));
    QVERIFY(!readySpy.wait(200));
    QCOMPARE(readySpy.count(), 0);

    // another label is a separate reading for the same version
    QVERIFY(!NgFacts::instance()->facts(path, QStringLiteral("application/pdf"), false, modified, file.size()));
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1 && readySpy.last().at(0).toString() == path, 5000);
    QVERIFY(NgFacts::instance()->facts(path, QStringLiteral("application/pdf"), false, modified, file.size()));
}

QTEST_GUILESS_MAIN(NgContentTypeTest)

#include "ngcontenttypetest.moc"
