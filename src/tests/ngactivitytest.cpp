/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"
#include "kitemviews/private/ngfacts.h"

#include <KConfigGroup>
#include <KFileMetaData/UserMetaData>
#include <KSharedConfig>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLockFile>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <vector>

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
    void outputIsMarked();
    void outputNeverTakesAName();
    void outputOfPages();
    void archiveGoesToItsOwnFolder();
    void sameNameAtTheSameTime();
    void failedOrStoppedLeavesNothing();
    void folderRenamedMeanwhile();
    void jobSaysHowItEnded_data();
    void jobSaysHowItEnded();
    void actionSaysWhatItMade();
    void transcriptionsOfOneName();
    void manyFilesAreToldOnce();
    void historyKeepsNoPassword();
    void historyIsShortened();
    void historyInUseIsWaitedFor();
    void clearedHistoryStaysCleared();
    void historyOfOlderReaders();
    void failedActionIsNotDone();
    void endedAfterItsDolphinIsSaid_data();
    void endedAfterItsDolphinIsSaid();
    void queueLeftBehindIsSaid();
    void pinsOfADiskThatIsAwayStay();
    void factsOfTheFolderOneIsInComeFirst();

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
    /** ng-job at work in the folder: a shell with @p script, where $1 and $2 are what it makes (and nobody in the way) */
    void startJob(QProcess &job, const QString &script, const QStringList &makes, const QString &progress = QString())
    {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("DBUS_SESSION_BUS_ADDRESS"), QStringLiteral("unix:path=/nonexistent"));
        environment.insert(QStringLiteral("NG_PROGRESS_FILE"), progress);
        job.setProcessEnvironment(environment);
        job.setWorkingDirectory(m_folder->path());
        job.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        job.start(QStringLiteral(NG_JOB_FOLDER "/ng-job"), QStringList{QStringLiteral("--"), QStringLiteral("sh"), QStringLiteral("-c"), script, QStringLiteral("sh")} + makes);
    }
    int runJob(const QString &script, const QStringList &makes)
    {
        QProcess job;
        startJob(job, script, makes);
        return job.waitForFinished(30000) ? job.exitCode() : -1;
    }
    /** everything in the folder, the hidden files too */
    QStringList there() const
    {
        return QDir(m_folder->path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    }
    QByteArray textOf(const QString &name) const
    {
        QFile file(m_folder->filePath(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(none)");
    }
    bool m_python = false;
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
    m_python = !QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty(); // (ng-job is written in it)
}

void NgActivityTest::init()
{
    m_folder.reset(new QTemporaryDir(m_place.filePath(QStringLiteral("folder-XXXXXX"))));
    QVERIFY(m_folder->isValid());
    NgActivity::clearHistory();
}

void NgActivityTest::outputIsMarked()
{
    // only the name of the result changes
    const QStringList arguments{QStringLiteral("-layout"), QStringLiteral("/a/report.pdf"), QStringLiteral("report.txt")};
    QCOMPARE(NgActivity::withOwnOutput(QStringLiteral("pdftotext"), arguments),
             (QStringList{QStringLiteral("-layout"), QStringLiteral("/a/report.pdf"), QStringLiteral("{output}/report.txt")}));
    QCOMPARE(NgActivity::withOwnOutput(QStringLiteral("bsdtar"), {QStringLiteral("-C"), QStringLiteral("photos")}).constLast(), QStringLiteral("{output}/photos/"));
    // the user's own actions are theirs
    const QStringList own{QStringLiteral("-c"), QStringLiteral("report.txt")};
    QCOMPARE(NgActivity::withOwnOutput(QStringLiteral("sh"), own), own);
}

void NgActivityTest::outputNeverTakesAName()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    const QString write = QStringLiteral("echo new > \"$1\"");
    const QStringList makes{QStringLiteral("{output}/report.txt")};
    QCOMPARE(runJob(write, makes), 0);
    QCOMPARE(there(), QStringList{QStringLiteral("report.txt")});
    touch(QStringLiteral("report.txt"));
    QCOMPARE(runJob(write, makes), 0);
    QCOMPARE(runJob(write, makes), 0);
    QCOMPARE(there(), (QStringList{QStringLiteral("report (1).txt"), QStringLiteral("report (2).txt"), QStringLiteral("report.txt")}));
    QCOMPARE(textOf(QStringLiteral("report.txt")), QByteArray("mine"));
    QCOMPARE(textOf(QStringLiteral("report (2).txt")), QByteArray("new\n"));
    // a link that leads nowhere has its name too; and two files made at once keep the same number
    QVERIFY(QFile::link(QStringLiteral("/nonexistent"), m_folder->filePath(QStringLiteral("clip (audio).mka"))));
    QCOMPARE(runJob(QStringLiteral("echo v > \"$1\"; echo a > \"$2\""), {QStringLiteral("{output}/clip (video).mkv"), QStringLiteral("{output}/clip (audio).mka")}), 0);
    QCOMPARE(textOf(QStringLiteral("clip (video) (1).mkv")), QByteArray("v\n"));
    QCOMPARE(textOf(QStringLiteral("clip (audio) (1).mka")), QByteArray("a\n"));
    QVERIFY(!QFile::exists(m_folder->filePath(QStringLiteral("clip (video).mkv"))));
}

void NgActivityTest::outputOfPages()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    // pdftoppm is given a beginning, and adds the number of the page; and magick makes a file for each picture where the
    // format holds only one ("ball-0.png" for "ball.png")
    const QString pages = QStringLiteral("for n in 1 2; do echo $n > \"${1%.png}-$n.png\"; done");
    touch(QStringLiteral("report.png"));
    touch(QStringLiteral("report-old.png"));
    QCOMPARE(runJob(pages, {QStringLiteral("{output}/report")}), 0);
    QCOMPARE(textOf(QStringLiteral("report-2.png")), QByteArray("2\n"));
    // (not among the pages of another, also where only one of them has that name, or none)
    QVERIFY(QFile::remove(m_folder->filePath(QStringLiteral("report-1.png"))));
    QVERIFY(QFile::rename(m_folder->filePath(QStringLiteral("report-2.png")), m_folder->filePath(QStringLiteral("report-07.png"))));
    QCOMPARE(runJob(pages, {QStringLiteral("{output}/report.png")}), 0);
    QCOMPARE(there(),
             (QStringList{QStringLiteral("report (1)-1.png"), QStringLiteral("report (1)-2.png"), QStringLiteral("report-07.png"), QStringLiteral("report-old.png"),
                          QStringLiteral("report.png")}));
}

void NgActivityTest::archiveGoesToItsOwnFolder()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    QVERIFY(QDir(m_folder->path()).mkdir(QStringLiteral("photos")));
    touch(QStringLiteral("photos/a.txt"));
    // (an archive can make its folders read-only)
    const QString unpack = QStringLiteral("mkdir \"$1/in\" && echo new > \"$1/a.txt\" && chmod 555 \"$1/in\" \"$1\"");
    QCOMPARE(runJob(unpack, {QStringLiteral("{output}/photos/")}), 0);
    QCOMPARE(there(), (QStringList{QStringLiteral("photos"), QStringLiteral("photos (1)")}));
    QCOMPARE(textOf(QStringLiteral("photos/a.txt")), QByteArray("mine"));
    QCOMPARE(textOf(QStringLiteral("photos (1)/a.txt")), QByteArray("new\n"));
    QVERIFY(runJob(unpack + QStringLiteral("; exit 1"), {QStringLiteral("{output}/photos/")}) != 0);
    QCOMPARE(there().count(), 2);
    QVERIFY(QFile::setPermissions(m_folder->filePath(QStringLiteral("photos (1)/in")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
}

void NgActivityTest::sameNameAtTheSameTime()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    // eight jobs that all make "talk.txt", and "talk" as a folder: each finds a name of its own, and nothing is lost
    constexpr int count = 8;
    std::vector<std::unique_ptr<QProcess>> jobs;
    const QString gate = m_place.filePath(QStringLiteral("gate"));
    QFile::remove(gate);
    for (int i = 0; i < count; ++i) {
        jobs.push_back(std::make_unique<QProcess>());
        startJob(*jobs.back(),
                 QStringLiteral("echo %1 > \"$1\"; echo %1 > \"$2/who\"; while [ -d '%3' ] && [ ! -e '%2' ]; do sleep 0.05; done").arg(QString::number(i), gate, m_place.path()),
                 {QStringLiteral("{output}/talk.txt"), QStringLiteral("{output}/talk/")});
    }
    QTRY_COMPARE_WITH_TIMEOUT(QDir(m_folder->path()).entryList({QStringLiteral(".dolphin-ng-*")}, QDir::Dirs | QDir::Hidden).count(), count, 20000);
    QCOMPARE(there().count(), count); // (nothing has its name before it is whole)
    QFile open(gate);
    QVERIFY(open.open(QIODevice::WriteOnly));
    QSet<QByteArray> files, folders;
    for (const auto &job : jobs) {
        QVERIFY(job->waitForFinished(30000));
        QCOMPARE(job->exitCode(), 0);
    }
    for (int i = 0; i < count; ++i) {
        const QString number = i ? QStringLiteral(" (%1)").arg(i) : QString();
        files.insert(textOf(QStringLiteral("talk%1.txt").arg(number)));
        folders.insert(textOf(QStringLiteral("talk%1/who").arg(number)));
    }
    QCOMPARE(files.count(), count);
    QCOMPARE(folders.count(), count);
    QCOMPARE(there().count(), 2 * count);
}

void NgActivityTest::failedOrStoppedLeavesNothing()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    touch(QStringLiteral("clip.mp4"));
    const QStringList makes{QStringLiteral("{output}/clip.mp4")};
    QCOMPARE(runJob(QStringLiteral("echo half > \"$1\"; exit 3"), makes), 3);
    QCOMPARE(there(), QStringList{QStringLiteral("clip.mp4")});
    QProcess job;
    startJob(job, QStringLiteral("echo half > \"$1\"; echo ready; sleep 60"), makes);
    QVERIFY(job.waitForReadyRead(20000));
    job.terminate();
    QVERIFY(job.waitForFinished(20000));
    QCOMPARE(there(), QStringList{QStringLiteral("clip.mp4")});
    QCOMPARE(textOf(QStringLiteral("clip.mp4")), QByteArray("mine"));
}

void NgActivityTest::folderRenamedMeanwhile()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    // what is made stays in the folder it is made in, also when another takes that folder's name
    const QString folder = m_folder->path(), renamed = folder + QStringLiteral("-renamed");
    QProcess job;
    startJob(job, QStringLiteral("echo ready; read go; echo made > \"$1\""), {QStringLiteral("{output}/a.txt")});
    QVERIFY(job.waitForReadyRead(20000));
    QVERIFY(QDir().rename(folder, renamed));
    QVERIFY(QDir().mkdir(folder));
    touch(QStringLiteral("a.txt"));
    job.write("go\n");
    QVERIFY(job.waitForFinished(20000));
    QCOMPARE(job.exitCode(), 0);
    QCOMPARE(there(), QStringList{QStringLiteral("a.txt")});
    QCOMPARE(textOf(QStringLiteral("a.txt")), QByteArray("mine"));
    QCOMPARE(QDir(renamed).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList{QStringLiteral("a.txt")});
}

void NgActivityTest::jobSaysHowItEnded_data()
{
    QTest::addColumn<QStringList>("command");
    QTest::addColumn<QByteArray>("said");
    const QString sh = QStringLiteral("sh"), c = QStringLiteral("-c"), made = QStringLiteral("{output}/a.txt");
    QTest::newRow("done") << QStringList{sh, c, QStringLiteral("exit 0")} << QByteArray("done");
    QTest::newRow("made") << QStringList{sh, c, QStringLiteral("echo a > \"$1\""), sh, made} << QByteArray("done\na.txt");
    QTest::newRow("failed") << QStringList{sh, c, QStringLiteral("exit 4")} << QByteArray("failed");
    QTest::newRow("made nothing") << QStringList{sh, c, QStringLiteral("exit 0"), sh, made} << QByteArray("failed");
    QTest::newRow("no such program") << QStringList{QStringLiteral("ng-no-such-program"), made} << QByteArray("failed");
}

void NgActivityTest::jobSaysHowItEnded()
{
    if (!m_python) {
        QSKIP("ng-job needs python3");
    }
    QFETCH(QStringList, command);
    QFETCH(QByteArray, said);
    QProcess job;
    const QString progress = m_place.filePath(QStringLiteral("progress"));
    QFile::remove(progress);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("NG_PROGRESS_FILE"), progress);
    job.setProcessEnvironment(environment);
    job.setWorkingDirectory(m_folder->path());
    job.start(QStringLiteral(NG_JOB_FOLDER "/ng-job"), QStringList{QStringLiteral("--")} + command);
    QVERIFY(job.waitForFinished(20000));
    QFile file(progress);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), said);
    QCOMPARE(there(), said.contains('\n') ? QStringList{QStringLiteral("a.txt")} : QStringList());
}

void NgActivityTest::actionSaysWhatItMade()
{
    if (!m_python || QStandardPaths::findExecutable(QStringLiteral("magick")).isEmpty()) {
        QSKIP("needs python3 and magick");
    }
    QImage photo(4, 4, QImage::Format_RGB32);
    photo.fill(Qt::red);
    QVERIFY(photo.save(m_folder->filePath(QStringLiteral("photo.bmp"))));
    touch(QStringLiteral("photo.png"));
    const QUrl url = QUrl::fromLocalFile(m_folder->filePath(QStringLiteral("photo.bmp")));
    QVERIFY(NgActivity::self()->start(url, QStringLiteral("To PNG"), QStringLiteral("magick"), {url.toLocalFile(), QStringLiteral("photo.png")}, m_folder->path()));
    QTRY_COMPARE_WITH_TIMEOUT(NgActivity::history().count(), 1, 20000);
    const auto done = NgActivity::history().constFirst();
    QVERIFY(!done.failed && !done.stopped && !done.unknown);
    QCOMPARE(done.results, QStringList{QStringLiteral("photo (1).png")});
    QCOMPARE(QImage(m_folder->filePath(QStringLiteral("photo (1).png"))).convertToFormat(photo.format()), photo);
    QCOMPARE(textOf(QStringLiteral("photo.png")), QByteArray("mine"));
    // tied to its source, also with no view that saw it appear
    QTRY_COMPARE(NgActivity::self()->parentOf(QUrl::fromLocalFile(m_folder->filePath(QStringLiteral("photo (1).png")))), url);
}

void NgActivityTest::transcriptionsOfOneName()
{
    if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty() || QStandardPaths::findExecutable(QStringLiteral("file")).isEmpty()) {
        QSKIP("ng-transcribe needs ffmpeg and file");
    }
    // a whisper that writes what it was given, once told to; "talk.ogg" and "talk.wav" at the same time, and a film
    QFile whisper(m_place.filePath(QStringLiteral("whisper")));
    QVERIFY(whisper.open(QIODevice::WriteOnly | QIODevice::Truncate));
    whisper.write("#!/bin/bash\nsrt=\nwhile [ $# -gt 0 ]; do case \"$1\" in -of) of=$2 ;; -osrt) srt=1 ;; esac; shift; done\n"
                  "while [ -d \"${GATE%/*}\" ] && [ ! -e \"$GATE\" ]; do sleep 0.05; done\n[ \"$SAYS\" = fail ] && { echo half > \"$of.txt\"; exit 1; }\n"
                  "echo \"$SAYS\" > \"$of.txt\"; [ -z \"$srt\" ] || echo \"$SAYS\" > \"$of.srt\"\n");
    whisper.close();
    QVERIFY(whisper.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    const QString gate = m_place.filePath(QStringLiteral("whisper-gate"));
    QFile::remove(gate);
    QProcess make;
    make.setWorkingDirectory(m_folder->path());
    make.start(QStringLiteral("sh"),
               {QStringLiteral("-c"), QStringLiteral("ffmpeg -loglevel error -f lavfi -i sine=d=1 talk.wav && cp talk.wav talk.ogg && cp talk.wav bad.wav && "
                                                     "ffmpeg -loglevel error -f lavfi -i testsrc=d=1:s=64x64 -f lavfi -i sine=d=1 -c:v ffv1 -c:a flac talk.mkv")});
    QVERIFY(make.waitForFinished(30000) && make.exitCode() == 0);
    touch(QStringLiteral("talk.txt"));
    touch(QStringLiteral("talk (1).srt"));
    const QStringList before = there();

    std::vector<std::unique_ptr<QProcess>> jobs;
    const QStringList sources{QStringLiteral("talk.wav"), QStringLiteral("talk.ogg"), QStringLiteral("talk.mkv"), QStringLiteral("bad.wav")};
    for (const QString &source : sources) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("HOME"), m_place.path());
        environment.insert(QStringLiteral("NG_JOB"), QStringLiteral("1"));
        environment.insert(QStringLiteral("DBUS_SESSION_BUS_ADDRESS"), QStringLiteral("unix:path=/nonexistent"));
        environment.insert(QStringLiteral("NG_WHISPER"), whisper.fileName());
        environment.insert(QStringLiteral("NG_WHISPER_MODEL"), whisper.fileName());
        environment.insert(QStringLiteral("GATE"), gate);
        environment.insert(QStringLiteral("SAYS"), source == QLatin1String("bad.wav") ? QStringLiteral("fail") : source);
        jobs.push_back(std::make_unique<QProcess>());
        jobs.back()->setProcessEnvironment(environment);
        jobs.back()->start(QStringLiteral(NG_JOB_FOLDER "/ng-transcribe"), {m_folder->filePath(source)});
    }
    // each has its name from the start: three texts and "bad.txt", and the film's subtitles
    QTRY_COMPARE_WITH_TIMEOUT(there().count(), before.count() + 5, 20000);
    // (somebody writes in one of the empty files meanwhile: it is theirs)
    touch(QStringLiteral("bad.txt"));
    QFile open(gate);
    QVERIFY(open.open(QIODevice::WriteOnly));
    for (const auto &job : jobs) {
        QVERIFY(job->waitForFinished(30000));
        QCOMPARE(job->exitCode(), job == jobs.back() ? 1 : 0);
    }
    QCOMPARE(textOf(QStringLiteral("talk.txt")), QByteArray("mine"));
    QCOMPARE(textOf(QStringLiteral("talk (1).srt")), QByteArray("mine"));
    QCOMPARE(textOf(QStringLiteral("bad.txt")), QByteArray("mine"));
    QStringList said;
    QString film;
    const QStringList after = there();
    for (const QString &name : after) {
        if (name.endsWith(QLatin1String(".txt")) && name.startsWith(QLatin1String("talk ("))) {
            said.append(QString::fromUtf8(textOf(name)).trimmed());
            film = said.constLast() == QLatin1String("talk.mkv") ? name.chopped(4) : film;
        }
    }
    said.sort();
    QCOMPARE(said, (QStringList{QStringLiteral("talk.mkv"), QStringLiteral("talk.ogg"), QStringLiteral("talk.wav")}));
    QCOMPARE(textOf(film + QStringLiteral(".srt")), QByteArray("talk.mkv\n"));
    QCOMPARE(after.count(), before.count() + 5);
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
    done.results = {QStringLiteral("a\tb.txt"), QStringLiteral("a\nb.txt"), QStringLiteral("c.txt")}; // (the first two would part the line)
    NgActivity::self()->addToHistory(QStringLiteral("io-1-1"), done);
    NgActivity::self()->addToHistory(QStringLiteral("io-1-1"), done); // (seen by two Dolphins: one line)

    QFile file(historyFile());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray text = file.readAll();
    QCOMPARE(text.count('\n'), 2); // (the first says when it was cleared)
    QVERIFY(!text.contains("secret"));
    const auto history = NgActivity::history();
    QCOMPARE(history.count(), 1);
    QCOMPARE(history.constFirst().url, QUrl(QStringLiteral("ftp://anna@example.org/a.txt")));
    QCOMPARE(history.constFirst().results, QStringList{QStringLiteral("c.txt")});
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

    // at the limit, line after line: never over it, and with a line longer than all the rest
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArray("io-9-1\t1\t2\t0\tCopy\tfile:///a\t") + QByteArray(1024 * 1024 - 100, 'x') + '\n');
    file.close();
    for (int i = 0; i < 3; ++i) {
        done.results = i == 1 ? QStringList(200000, QStringLiteral("page.png")) : QStringList();
        NgActivity::self()->addToHistory(QStringLiteral("io-10-%1").arg(i), done);
        QVERIFY(QFileInfo(historyFile()).size() < 1024 * 1024);
        QCOMPARE(NgActivity::history(1).constFirst().id, QStringLiteral("io-10-%1").arg(i));
    }
    QCOMPARE(NgActivity::history(2).constLast().results.constFirst(), QStringLiteral("page.png"));
}

void NgActivityTest::historyInUseIsWaitedFor()
{
    NgActivity::Done done;
    done.label = QStringLiteral("Copy");
    done.url = QUrl::fromLocalFile(QStringLiteral("/a.txt"));
    done.startedAt = done.endedAt = QDateTime::currentMSecsSinceEpoch() + 1000;
    {
        QLockFile lock(historyFile() + QStringLiteral(".lock"));
        QVERIFY(lock.tryLock(1000));
        NgActivity::self()->addToHistory(QStringLiteral("io-11-1"), done);
        QCOMPARE(NgActivity::history().count(), 0); // (not beside whoever holds it)
    }
    QTRY_COMPARE_WITH_TIMEOUT(NgActivity::history().count(), 1, 20000);
}

void NgActivityTest::clearedHistoryStaysCleared()
{
    NgActivity::Done done;
    done.label = QStringLiteral("Download");
    done.url = QUrl::fromLocalFile(QStringLiteral("/a.txt"));
    done.startedAt = done.endedAt = QDateTime::currentMSecsSinceEpoch() + 5;
    NgActivity::self()->addToHistory(QStringLiteral("dl-1-1"), done);
    QCOMPARE(NgActivity::history().count(), 1);
    QTRY_VERIFY(QDateTime::currentMSecsSinceEpoch() > done.endedAt);
    NgActivity::clearHistory();
    QCOMPARE(NgActivity::history().count(), 0);
    NgActivity::self()->addToHistory(QStringLiteral("dl-1-1"), done); // (its folder is opened again, or another Dolphin NG tells it late)
    QCOMPARE(NgActivity::history().count(), 0);
    done.endedAt = QDateTime::currentMSecsSinceEpoch();
    NgActivity::self()->addToHistory(QStringLiteral("dl-1-2"), done);
    QCOMPARE(NgActivity::history().count(), 1);
}

void NgActivityTest::historyOfOlderReaders()
{
    // a Dolphin NG that knows only "stopped" (1) and done does not say that a failed work is done
    NgActivity::Done done;
    done.label = QStringLiteral("Copy");
    done.url = QUrl::fromLocalFile(QStringLiteral("/a.txt"));
    done.startedAt = done.endedAt = QDateTime::currentMSecsSinceEpoch() + 5;
    done.failed = true;
    NgActivity::self()->addToHistory(QStringLiteral("io-12-1"), done);
    done.failed = false;
    done.unknown = true;
    NgActivity::self()->addToHistory(QStringLiteral("io-12-2"), done);
    QFile file(historyFile());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QList<QByteArray> lines = file.readAll().trimmed().split('\n');
    QCOMPARE(lines.count(), 3);
    QCOMPARE(lines.at(1).split('\t').at(3), QByteArray("1"));
    QCOMPARE(lines.at(2).split('\t').at(3), QByteArray("1"));
    const auto history = NgActivity::history();
    QVERIFY(history.at(1).failed && !history.at(1).stopped && !history.at(1).unknown);
    QVERIFY(history.at(0).unknown && !history.at(0).stopped && !history.at(0).failed);
}

void NgActivityTest::failedActionIsNotDone()
{
    if (!m_python) {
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

void NgActivityTest::endedAfterItsDolphinIsSaid_data()
{
    QTest::addColumn<QByteArray>("left");
    QTest::addColumn<QString>("how");
    QTest::addColumn<bool>("inUse"); // the history cannot be written at first
    QTest::newRow("failed") << QByteArray("failed") << QStringLiteral("failed") << false;
    QTest::newRow("done") << QByteArray("done\nclip (1).mp4") << QStringLiteral("done") << false;
    QTest::newRow("killed at work") << QByteArray("37\n") << QStringLiteral("unknown") << false;
    QTest::newRow("history in use") << QByteArray("failed") << QStringLiteral("failed") << true;
}

void NgActivityTest::endedAfterItsDolphinIsSaid()
{
    QFETCH(QByteArray, left);
    QFETCH(QString, how);
    QFETCH(bool, inUse);
    // what a Dolphin NG that was closed left: its list, with a work that is over, and the outcome ng-job wrote
    // (no process has these numbers: they are past the kernel's highest)
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QLockFile lock(historyFile() + QStringLiteral(".lock"));
    QVERIFY(!inUse || lock.tryLock(1000));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QFile progress(runtime + QStringLiteral("/dolphin-ng-progress-5000001-1"));
    QVERIFY(progress.open(QIODevice::WriteOnly) && progress.write(left) == left.size());
    progress.close();
    // (the clock of the files is some milliseconds behind: not before the history was cleared)
    QVERIFY(progress.open(QIODevice::ReadWrite) && progress.setFileTime(QDateTime::fromMSecsSinceEpoch(now + 1000), QFileDevice::FileModificationTime));
    progress.close();
    QFile list(runtime + QStringLiteral("/dolphin-ng-activity-5000001"));
    QVERIFY(list.open(QIODevice::WriteOnly));
    list.write(QStringLiteral("5000002\tfile:///home/somebody/clip.mkv\tTo MP4\u2026\t%1\t1\tffmpeg\t1798317228050\n").arg(progress.fileName()).toUtf8());
    list.close();
    QSignalSpy changed(NgActivity::self(), &NgActivity::changed); // (it sees a new list in the runtime directory by itself)
    if (inUse) {
        QVERIFY(!changed.wait(2000));
        QVERIFY(progress.exists()); // (kept until the history has it)
        QVERIFY(list.exists());
        lock.unlock();
    }
    QTRY_COMPARE_WITH_TIMEOUT(NgActivity::history().count(), 1, 20000);
    const auto done = NgActivity::history().constFirst();
    QCOMPARE(done.id, QStringLiteral("5000002-1798317228"));
    QCOMPARE(done.label, QStringLiteral("To MP4"));
    QCOMPARE(done.failed, how == QLatin1String("failed"));
    QCOMPARE(done.unknown, how == QLatin1String("unknown"));
    QVERIFY(!done.stopped);
    QCOMPARE(done.results, how == QLatin1String("done") ? QStringList{QStringLiteral("clip (1).mp4")} : QStringList());
    QTRY_VERIFY(!progress.exists());
    QTRY_VERIFY(!list.exists());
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

void NgActivityTest::factsOfTheFolderOneIsInComeFirst()
{
    const QDir folder(m_folder->path());
    QVERIFY(folder.mkdir(QStringLiteral("a")) && folder.mkdir(QStringLiteral("b")));
    constexpr int count = 150;
    for (int i = 0; i < count; ++i) {
        touch(QStringLiteral("a/%1.txt").arg(i));
        touch(QStringLiteral("b/%1.txt").arg(i));
    }
    QStringList read;
    const auto connection = connect(NgFacts::instance(), &NgFacts::ready, this, [&read](const QString &path) {
        read.append(QFileInfo(path).dir().dirName());
    });
    const auto ask = [this](const QString &which) {
        for (int i = 0; i < count; ++i) {
            NgFacts::instance()->facts(m_folder->filePath(QStringLiteral("%1/%2.txt").arg(which).arg(i)), QStringLiteral("text/plain"), false, 1, 4);
        }
    };
    // into a folder, into another, and back before the first was read
    ask(QStringLiteral("a"));
    ask(QStringLiteral("b"));
    ask(QStringLiteral("a"));
    QTRY_COMPARE_WITH_TIMEOUT(read.count(), 2 * count, 60000);
    disconnect(connection);
    QCOMPARE(read.count(QStringLiteral("a")), count); // (each once)
    QVERIFY(read.mid(0, count).count(QStringLiteral("a")) >= count - 4); // (the last ones are read beside the first of the other)
}

QTEST_GUILESS_MAIN(NgActivityTest)

#include "ngactivitytest.moc"
