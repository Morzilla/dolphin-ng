/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"

#include <KConfigGroup>
#include <KFileMetaData/UserMetaData>
#include <KSharedConfig>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

/**
 * The work shown on the files (NgActivity): what a quick action makes never takes the place of a file that is there,
 * marking many files is told once, and the history says how each work ended. And the pinned files (NgPins).
 */
class NgActivityTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void outputNeverTakesAName();
    void outputOfPages();
    void outputOfAnAnimation();
    void archiveGoesToItsOwnFolder();
    void otherProgramsAreLeftAlone();
    void manyFilesAreToldOnce();
    void historyKeepsNoPassword();
    void historyIsShortened();
    void failedActionIsNotDone();
    void failedAfterItsDolphinIsSaid();
    void queueLeftBehindIsSaid();
    void pinsOfADiskThatIsAwayStay();

private:
    void touch(const QString &name)
    {
        QFile file(m_folder->filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("mine");
    }
    QString historyFile() const
    {
        return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/ng-history.tsv");
    }
    QTemporaryDir m_place;
    QScopedPointer<QTemporaryDir> m_folder;
};

void NgActivityTest::initTestCase()
{
    // (nothing of the user's: neither the settings, nor the history, nor the list of the work going on)
    QVERIFY(m_place.isValid());
    for (const char *name : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) {
        QVERIFY(QDir(m_place.path()).mkpath(QString::fromLatin1(name)));
        qputenv(name, QFile::encodeName(m_place.filePath(QString::fromLatin1(name))));
    }
    QFile::setPermissions(m_place.filePath(QStringLiteral("XDG_RUNTIME_DIR")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    qputenv("PATH", QByteArray(QByteArray(NG_JOB_FOLDER) + ':' + qgetenv("PATH")));
}

void NgActivityTest::init()
{
    m_folder.reset(new QTemporaryDir(m_place.filePath(QStringLiteral("folder-XXXXXX"))));
    QVERIFY(m_folder->isValid());
    NgActivity::clearHistory();
}

void NgActivityTest::outputNeverTakesAName()
{
    const QStringList arguments{QStringLiteral("-layout"), m_folder->filePath(QStringLiteral("report.pdf")), QStringLiteral("report.txt")};
    const auto name = [&] {
        return NgActivity::withFreeOutput(QStringLiteral("pdftotext"), arguments, m_folder->path()).constLast();
    };
    // (with "./" before it: a name can begin with "-", or have a ":" that ffmpeg takes for an address)
    QCOMPARE(name(), QStringLiteral("./report.txt"));
    touch(QStringLiteral("report.txt"));
    QCOMPARE(name(), QStringLiteral("./report (1).txt"));
    touch(QStringLiteral("report (1).txt"));
    QCOMPARE(name(), QStringLiteral("./report (2).txt"));
    // only the name of the result changes
    QCOMPARE(NgActivity::withFreeOutput(QStringLiteral("pdftotext"), arguments, m_folder->path()).mid(0, 2), arguments.mid(0, 2));
}

void NgActivityTest::outputOfPages()
{
    // pdftoppm is given a beginning, and adds the number of the page
    const QStringList arguments{QStringLiteral("-png"), m_folder->filePath(QStringLiteral("report.pdf")), QStringLiteral("report")};
    touch(QStringLiteral("report.png"));
    touch(QStringLiteral("report-old.png"));
    QCOMPARE(NgActivity::withFreeOutput(QStringLiteral("pdftoppm"), arguments, m_folder->path()).constLast(), QStringLiteral("./report"));
    touch(QStringLiteral("report-02.png"));
    QCOMPARE(NgActivity::withFreeOutput(QStringLiteral("pdftoppm"), arguments, m_folder->path()).constLast(), QStringLiteral("./report (1)"));
}

void NgActivityTest::outputOfAnAnimation()
{
    // magick makes a file for each picture, "ball-0.png" and "ball-1.png", where the format holds only one
    QFile ball(m_folder->filePath(QStringLiteral("ball.gif")));
    QVERIFY(ball.open(QIODevice::WriteOnly));
    ball.write(QByteArray::fromBase64("R0lGODlhAQABAPAAAP8AAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQAAAAAACwAAAAAAQABAAACAkQBACH5BAAAAAAALAAAAAABAAEAgAAA/wAAAAICRAEAOw=="));
    ball.close();
    QImage photo(4, 4, QImage::Format_RGB32);
    photo.fill(Qt::red);
    QVERIFY(photo.save(m_folder->filePath(QStringLiteral("photo.bmp"))));
    const auto name = [&](const QString &from, const QString &to) {
        return NgActivity::withFreeOutput(QStringLiteral("magick"), {m_folder->filePath(from), to}, m_folder->path()).constLast();
    };
    touch(QStringLiteral("ball-old.png"));
    QCOMPARE(name(QStringLiteral("ball.gif"), QStringLiteral("ball.png")), QStringLiteral("./ball.png"));
    touch(QStringLiteral("ball-1.png"));
    QCOMPARE(name(QStringLiteral("ball.gif"), QStringLiteral("ball.png")), QStringLiteral("./ball (1).png"));
    QCOMPARE(name(QStringLiteral("ball.gif"), QStringLiteral("ball.jpg")), QStringLiteral("./ball.jpg"));
    // (a picture that is one: only its own name counts)
    touch(QStringLiteral("photo-1.png"));
    QCOMPARE(name(QStringLiteral("photo.bmp"), QStringLiteral("photo.png")), QStringLiteral("./photo.png"));
    touch(QStringLiteral("photo.png"));
    QCOMPARE(name(QStringLiteral("photo.bmp"), QStringLiteral("photo.png")), QStringLiteral("./photo (1).png"));
}

void NgActivityTest::archiveGoesToItsOwnFolder()
{
    const QDir folder(m_folder->path());
    QVERIFY(folder.mkdir(QStringLiteral("photos")));
    touch(QStringLiteral("photos/mine.txt"));
    const QStringList arguments = NgActivity::withFreeOutput(QStringLiteral("bsdtar"), {QStringLiteral("-xf"), QStringLiteral("/a/photos.zip"), QStringLiteral("-C"), QStringLiteral("photos")}, m_folder->path());
    QCOMPARE(arguments.constLast(), QStringLiteral("./photos (1)"));
    QVERIFY(folder.exists(QStringLiteral("photos (1)")));
}

void NgActivityTest::otherProgramsAreLeftAlone()
{
    touch(QStringLiteral("report.txt"));
    const QStringList arguments{QStringLiteral("-c"), QStringLiteral("report.txt")};
    QCOMPARE(NgActivity::withFreeOutput(QStringLiteral("sh"), arguments, m_folder->path()), arguments);
}

void NgActivityTest::manyFilesAreToldOnce()
{
    NgActivity *activity = NgActivity::self();
    QSignalSpy spy(activity, &NgActivity::changed);
    QList<QUrl> urls;
    for (int i = 0; i < 2000; ++i) {
        urls.append(QUrl::fromLocalFile(m_folder->filePath(QStringLiteral("file-%1").arg(i))));
    }
    {
        const NgActivity::Batch batch;
        for (const QUrl &url : std::as_const(urls)) {
            activity->set(url, 10, QStringLiteral("Deleting"));
        }
        QCOMPARE(spy.count(), 0);
    }
    QCOMPARE(spy.count(), 1);
    QCOMPARE(activity->entry(urls.constLast()).percent, 10);
    {
        const NgActivity::Batch batch;
        for (const QUrl &url : std::as_const(urls)) {
            activity->clear(url);
        }
    }
    QCOMPARE(spy.count(), 2);
    QVERIFY(activity->isEmpty());
    {
        const NgActivity::Batch batch; // (nothing happened: nothing to tell)
    }
    QCOMPARE(spy.count(), 2);
}

void NgActivityTest::historyKeepsNoPassword()
{
    NgActivity::Done done;
    done.label = QStringLiteral("Copy");
    done.url = QUrl(QStringLiteral("ftp://anna:secret@example.org/a.txt"));
    done.where = QUrl(QStringLiteral("smb://anna:secret@example.org/share"));
    done.startedAt = done.endedAt = QDateTime::currentMSecsSinceEpoch();
    done.failed = true;
    NgActivity::self()->addToHistory(QStringLiteral("io-1-1"), done);
    NgActivity::self()->addToHistory(QStringLiteral("io-1-1"), done); // (seen by two Dolphins: one line)

    QFile file(historyFile());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray text = file.readAll();
    QCOMPARE(text.count('\n'), 1);
    QVERIFY(!text.contains("secret"));
    const auto history = NgActivity::history();
    QCOMPARE(history.count(), 1);
    QCOMPARE(history.constFirst().url, QUrl(QStringLiteral("ftp://anna@example.org/a.txt")));
    QVERIFY(history.constFirst().failed);
    QVERIFY(!history.constFirst().stopped);
}

void NgActivityTest::historyIsShortened()
{
    QDir().mkpath(QFileInfo(historyFile()).path());
    QFile file(historyFile());
    QVERIFY(file.open(QIODevice::WriteOnly));
    for (int i = 0; i < 20000; ++i) {
        file.write(QStringLiteral("io-7-%1\t1\t2\t0\tCopy\tfile:///home/somebody/a/folder/with/a/name/file-%1.txt\tHome\n").arg(i, 6, 10, QLatin1Char('0')).toUtf8());
    }
    file.close();
    QVERIFY(QFileInfo(historyFile()).size() > 1024 * 1024);
    NgActivity::Done done;
    done.label = QStringLiteral("Copy");
    done.url = QUrl::fromLocalFile(QStringLiteral("/home/somebody/last.txt"));
    NgActivity::self()->addToHistory(QStringLiteral("io-8-1"), done);
    QVERIFY(QFileInfo(historyFile()).size() < 1024 * 1024);
    const auto history = NgActivity::history(3);
    QCOMPARE(history.count(), 3);
    QCOMPARE(history.at(0).id, QStringLiteral("io-8-1"));
    QCOMPARE(history.at(1).id, QStringLiteral("io-7-019999")); // (the older half went, and no line was cut)
    QVERIFY(NgActivity::history(100000).constLast().id.startsWith(QLatin1String("io-7-0")));
}

void NgActivityTest::failedActionIsNotDone()
{
    if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty()) {
        QSKIP("ng-job needs python3");
    }
    touch(QStringLiteral("good.txt"));
    touch(QStringLiteral("bad.txt"));
    const QUrl good = QUrl::fromLocalFile(m_folder->filePath(QStringLiteral("good.txt")));
    const QUrl bad = QUrl::fromLocalFile(m_folder->filePath(QStringLiteral("bad.txt")));
    QVERIFY(NgActivity::self()->start(good, QStringLiteral("Good"), QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("exit 0")}, m_folder->path()));
    QVERIFY(NgActivity::self()->start(bad, QStringLiteral("Bad"), QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("exit 3")}, m_folder->path()));
    QTRY_COMPARE_WITH_TIMEOUT(NgActivity::history().count(), 2, 20000);
    for (const auto &done : NgActivity::history()) {
        QCOMPARE(done.failed, done.url == bad);
        QVERIFY(!done.stopped);
    }
    // nothing of it stays in the runtime directory
    QVERIFY(QDir(QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation)).entryList({QStringLiteral("dolphin-ng-progress-*")}, QDir::Files).isEmpty());
}

void NgActivityTest::failedAfterItsDolphinIsSaid()
{
    // what a Dolphin NG that was closed left: its list, with a work that is over, and the outcome ng-job wrote
    // (no process has these numbers: they are past the kernel's highest)
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QFile progress(runtime + QStringLiteral("/dolphin-ng-progress-5000001-1"));
    QVERIFY(progress.open(QIODevice::WriteOnly) && progress.write("failed") == 6);
    progress.close();
    QFile list(runtime + QStringLiteral("/dolphin-ng-activity-5000001"));
    QVERIFY(list.open(QIODevice::WriteOnly));
    list.write(QStringLiteral("5000002\tfile:///home/somebody/clip.mkv\tTo MP4\u2026\t%1\t1\tffmpeg\t1798317228050\n").arg(progress.fileName()).toUtf8());
    list.close();
    NgActivity::self(); // (it sees a new list in the runtime directory by itself)
    QTRY_COMPARE_WITH_TIMEOUT(NgActivity::history().count(), 1, 10000);
    const auto done = NgActivity::history().constFirst();
    QCOMPARE(done.id, QStringLiteral("5000002-1798317228"));
    QCOMPARE(done.label, QStringLiteral("To MP4"));
    QVERIFY(done.failed);
    QVERIFY(!progress.exists());
    QVERIFY(!list.exists());
}

void NgActivityTest::queueLeftBehindIsSaid()
{
    touch(QStringLiteral("busy.txt"));
    const QUrl busy = QUrl::fromLocalFile(m_folder->filePath(QStringLiteral("busy.txt")));
    // (one action at a time on a file: the second waits)
    QVERIFY(NgActivity::self()->start(busy, QStringLiteral("First"), QStringLiteral("sleep"), {QStringLiteral("30")}, m_folder->path()));
    QVERIFY(NgActivity::self()->start(busy, QStringLiteral("Second"), QStringLiteral("sleep"), {QStringLiteral("0")}, m_folder->path()));
    QCOMPARE(NgActivity::self()->jobs().count(), 2);
    QVERIFY(QMetaObject::invokeMethod(QCoreApplication::instance(), "aboutToQuit"));
    QCOMPARE(NgActivity::self()->jobs().count(), 1);
    const auto history = NgActivity::history();
    QCOMPARE(history.count(), 1);
    QVERIFY(history.constFirst().label.startsWith(QLatin1String("Second")));
    QVERIFY(history.constFirst().stopped);
    NgActivity::self()->cancel(busy);
    QTRY_COMPARE_WITH_TIMEOUT(NgActivity::self()->jobs().count(), 0, 10000);
    QVERIFY(NgActivity::history(1).constFirst().stopped);
}

void NgActivityTest::pinsOfADiskThatIsAwayStay()
{
    touch(QStringLiteral("kept.txt"));
    touch(QStringLiteral("thrown.txt"));
    const QString kept = m_folder->filePath(QStringLiteral("kept.txt")), thrown = m_folder->filePath(QStringLiteral("thrown.txt"));
    KFileMetaData::UserMetaData metadata(kept);
    if (!metadata.isSupported()) {
        QSKIP("no extended attributes here");
    }
    metadata.setAttribute(QStringLiteral("ng.pinned"), QStringLiteral("1"));
    const QString away = QStringLiteral("/run/media/ng-nobody/A disk/Photos");
    NgPins *pins = NgPins::self();
    for (const QString &path : {kept, thrown, away}) {
        pins->set(path, true);
    }
    QVERIFY(QFile::remove(thrown));
    pins->prune();
    QCOMPARE(pins->paths(), (QStringList{kept, away}));
}

QTEST_GUILESS_MAIN(NgActivityTest)

#include "ngactivitytest.moc"
