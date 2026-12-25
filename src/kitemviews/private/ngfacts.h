/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef NGFACTS_H
#define NGFACTS_H

#include "dolphin_export.h"

#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QThreadPool>
#include <QVariantMap>

#include <atomic>
#include <memory>

/**
 * dolphin-ng: what the Dossier card tells about a file beyond its name and dates — what is inside it (pages and
 * words, size in pixels and when it was taken, duration and quality...), where it came from and how it is labelled.
 * Read in the background with KFileMetaData (the extractors the information panel uses, without Baloo), only for
 * the cards that ask, and kept until the file changes.
 */
struct NgFact {
    QString value; // large: "24", "4032×3024", "2:47"
    QString word; // below it: "pages", "12 megapixel", "duration"
};

struct NgMixPart {
    QColor colour;
    int count = 0;
    QString label; // "8 PDF", "3 sheets"
};

struct NgFileFacts {
    QList<NgFact> facts; // at most three
    int ownFacts = 0; // how many of them the file itself told (the rest: its size and format, from the file system)
    QList<NgMixPart> mix; // folders: what they hold, the most first
    QString lastName; // folders: the entry changed last
    QDateTime lastWhen;
    QString origin; // the site it was downloaded from
    QString madeFrom; // the path of the file a quick action made it from (ngFileMadeFrom)
    QString madeBy; // that action's name
    enum Who { Nobody, Camera, Artist, Author, Program };
    Who whoKind = Nobody;
    QString who; // "Pixel 8", "Artist · Album (2025)", "Finance team"
    QStringList tags;
    int rating = 0; // 0..10, as in Baloo
    // what the Information panel's preview draws in its bar, by kind: the values as read, not yet worded (keys in
    // ngfacts.cpp: fnumber, shutter, iso, focal, width, height, taken; pages, words, minutes; duration, fps, bitrate;
    // sampleRate, channels, artist, title; lines, encoding, eol, indent, language; files, folders, unpacked, packed)
    enum Bar { NoBar, Photo, Pages, Video, Audio, Code, Archive };
    Bar bar = NoBar;
    QVariantMap detail;
    struct Entry {
        QString name;
        qint64 size = 0;
        int count = 0; // a folder: the files under it (0: a file)
    };
    QList<Entry> entries; // archives: the top level, folders first, at most eight
    // folders: the tags of what is inside (its files and those of its subfolders, one level down), the most used first,
    // with how many carry each
    QList<std::pair<QString, int>> innerTags;
};

/**
 * dolphin-ng: the "Content" column: the first thing the file itself tells, with its unit ("24 pages", "2:47",
 * "4032×3024"), or what a folder holds ("8 PDF · 3 images"); empty when the file tells nothing. @p sortKey: for
 * sorting, the unit first and then the amount, so pages go with pages and seconds with seconds. @p group: the
 * heading of the unit when the view is grouped ("Pages", "Duration", "Pixels").
 */
DOLPHIN_EXPORT QString ngContentText(const NgFileFacts &facts, QString *sortKey = nullptr, QString *group = nullptr);

class DOLPHIN_EXPORT NgFacts : public QObject
{
    Q_OBJECT

public:
    static NgFacts *instance();

    /**
     * The facts of the local file or folder at @p path, or nullptr while they are being read: ready(path) follows.
     * @p modified and @p size tell when the cached facts are stale.
     */
    const NgFileFacts *facts(const QString &path, const QString &mime, bool isDir, qint64 modified, qint64 size);

    /**
     * What is told by the file's attributes changed (its tags, its rating: the file's dates and size stay the same):
     * the facts are read again, and the cards of the file are laid out again.
     */
    void attributesChanged(const QString &path);

    /** Forgets everything read for @p path (all types and pending reads): the file changed on disk. */
    void forget(const QString &path);

Q_SIGNALS:
    void ready(const QString &path);
    void changed(const QString &path);

private:
    explicit NgFacts(QObject *parent = nullptr);
    void
    store(const QString &path, const QString &mime, qint64 modified, qint64 size, const NgFileFacts &facts, const std::shared_ptr<std::atomic_bool> &token);
    void schedule();
    void evict();
    void dropQueued();

    struct Entry {
        qint64 modified = 0;
        qint64 size = 0;
        bool pending = true;
        NgFileFacts facts;
        quint64 stamp = 0;
        std::shared_ptr<std::atomic_bool> token;
    };
    int m_doneCount = 0; // completed entries (evict() can skip its scan while there are none)
    struct Queued {
        QString path;
        QString mime;
        bool isDir = false;
        qint64 modified = 0;
        qint64 size = 0;
        std::shared_ptr<std::atomic_bool> token;
    };
    // dolphin-ng: nested by path, then by the type it is read as, so that forgetting a path or its folder is O(1)
    // instead of a scan of the whole cache; completed entries are kept in least-recently-used order by stamp.
    QHash<QString, QHash<QString, Entry>> m_cache;
    int m_cacheCount = 0;
    quint64 m_stamp = 0;
    QList<Queued> m_queue;
    int m_running = 0;
    QThreadPool m_pool;
};

/**
 * dolphin-ng: the type a local file's contents tell, as opposed to the one its name tells (a PDF saved as .txt is a
 * PDF). Read in the background, once for each version of the file (its path, size and date), on low-priority threads,
 * and only for what has not been read before: asking is cheap and never touches the disk from the caller.
 */
class DOLPHIN_EXPORT NgContentType : public QObject
{
    Q_OBJECT

public:
    static NgContentType *instance();

    /** The type the contents told, when that version of the file was read already; empty while it is unknown. */
    QString known(const QString &path, qint64 modified, qint64 size) const;

    /** Asks for the type of this version of the file, once; found(path) follows when the answer is stored. */
    void request(const QString &path, qint64 modified, qint64 size);

    /** Forgets what was read for the file: it changed, perhaps keeping its size and its second. */
    void forget(const QString &path);

Q_SIGNALS:
    /** The type of the file at @p path was read: known() now answers for the version that was asked. */
    void found(const QString &path);
    /**
     * A request for @p path was dropped, failed or invalidated: known() is empty and an interested view may ask
     * again (after the negative-cache/backoff delay). Views clear their finished mark so the retry can reach them.
     */
    void retry(const QString &path);

private:
    explicit NgContentType(QObject *parent = nullptr);
    void store(const QString &path, qint64 modified, qint64 size, const QString &mime, const std::shared_ptr<std::atomic_bool> &token);
    void schedule();
    void evict();
    void scheduleRetry(const QString &path, int delayMs);

    struct Entry {
        qint64 modified = 0;
        qint64 size = 0;
        bool pending = true;
        QString mime;
        qint64 retryAfter = 0; // failed/empty read: next request is allowed after this time (ms since epoch)
        int failures = 0; // consecutive failed/empty reads for this version (drives bounded backoff)
        mutable quint64 stamp = 0;
        std::shared_ptr<std::atomic_bool> token;
    };
    struct Queued {
        QString path;
        qint64 modified = 0;
        qint64 size = 0;
        std::shared_ptr<std::atomic_bool> token;
    };
    QHash<QString, Entry> m_cache;
    int m_cacheSize = 0;
    int m_doneCount = 0; // completed entries (evict() can skip its scan while there are none)
    mutable quint64 m_stamp = 0;
    QList<Queued> m_queue;
    int m_running = 0;
    int m_abandoned = 0; // timed-out reads whose worker is still stuck (bounded spare threads keep a lane open)
    QThreadPool m_pool;
};

#endif
