/*
 * SPDX-FileCopyrightText: 2026 Morzilla
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "ngfacts.h"

#include "kitemviews/kitemlistwidget.h" // ngTr, ngKindFor

#include <KFileMetaData/Extractor>
#include <KFileMetaData/ExtractorCollection>
#include <KFileMetaData/Properties>
#include <KFileMetaData/SimpleExtractionResult>
#include <KFileMetaData/UserMetaData>
#include <KIO/Global>

#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLocale>
#include <QMimeDatabase>
#include <QMutex>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <memory>
#include <numeric>

#if defined(Q_OS_UNIX)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace
{
using KFileMetaData::Property::Property;

QString number(qint64 value)
{
    return QLocale().toString(value);
}

// "word" or "words" after a count
QString plural(qint64 count, const char *oneEn, const char *manyEn, const char *oneIt, const char *manyIt)
{
    return ngTrn(count, oneEn, manyEn, oneIt, manyIt);
}

QString duration(double seconds)
{
    const qint64 total = qRound64(seconds);
    const qint64 h = total / 3600, m = (total / 60) % 60, s = total % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2").arg(m).arg(s, 2, 10, QLatin1Char('0'));
}

// the name of a text file's language, for the editor's status line in the preview
QString ngLanguageName(const QString &name, const QString &mime)
{
    static const QHash<QString, QString> bySuffix{
        {QStringLiteral("py"), QStringLiteral("Python")},      {QStringLiteral("cpp"), QStringLiteral("C++")},       {QStringLiteral("cc"), QStringLiteral("C++")},
        {QStringLiteral("cxx"), QStringLiteral("C++")},        {QStringLiteral("h"), QStringLiteral("C/C++")},       {QStringLiteral("hpp"), QStringLiteral("C++")},
        {QStringLiteral("c"), QStringLiteral("C")},            {QStringLiteral("rs"), QStringLiteral("Rust")},       {QStringLiteral("go"), QStringLiteral("Go")},
        {QStringLiteral("js"), QStringLiteral("JavaScript")},  {QStringLiteral("mjs"), QStringLiteral("JavaScript")}, {QStringLiteral("ts"), QStringLiteral("TypeScript")},
        {QStringLiteral("tsx"), QStringLiteral("TypeScript")}, {QStringLiteral("jsx"), QStringLiteral("JavaScript")}, {QStringLiteral("java"), QStringLiteral("Java")},
        {QStringLiteral("kt"), QStringLiteral("Kotlin")},      {QStringLiteral("rb"), QStringLiteral("Ruby")},       {QStringLiteral("php"), QStringLiteral("PHP")},
        {QStringLiteral("sh"), QStringLiteral("Shell")},       {QStringLiteral("bash"), QStringLiteral("Shell")},    {QStringLiteral("zsh"), QStringLiteral("Shell")},
        {QStringLiteral("qml"), QStringLiteral("QML")},        {QStringLiteral("cmake"), QStringLiteral("CMake")},   {QStringLiteral("md"), QStringLiteral("Markdown")},
        {QStringLiteral("json"), QStringLiteral("JSON")},      {QStringLiteral("yaml"), QStringLiteral("YAML")},     {QStringLiteral("yml"), QStringLiteral("YAML")},
        {QStringLiteral("toml"), QStringLiteral("TOML")},      {QStringLiteral("xml"), QStringLiteral("XML")},       {QStringLiteral("html"), QStringLiteral("HTML")},
        {QStringLiteral("css"), QStringLiteral("CSS")},        {QStringLiteral("sql"), QStringLiteral("SQL")},       {QStringLiteral("lua"), QStringLiteral("Lua")},
        {QStringLiteral("ini"), QStringLiteral("INI")},        {QStringLiteral("conf"), QStringLiteral("Config")},   {QStringLiteral("txt"), QStringLiteral("Text")},
        {QStringLiteral("log"), QStringLiteral("Log")},        {QStringLiteral("csv"), QStringLiteral("CSV")},       {QStringLiteral("spec"), QStringLiteral("RPM spec")},
    };
    const QString suffix = QFileInfo(name).suffix().toLower();
    if (const auto it = bySuffix.constFind(suffix); it != bySuffix.constEnd()) {
        return *it;
    }
    if (name == QLatin1String("CMakeLists.txt")) {
        return QStringLiteral("CMake");
    }
    if (name == QLatin1String("Makefile")) {
        return QStringLiteral("Make");
    }
    const QString comment = QMimeDatabase().mimeTypeForName(mime).comment();
    return comment.isEmpty() ? QStringLiteral("Text") : comment;
}

QString aspect(int width, int height)
{
    if (width <= 0 || height <= 0) {
        return QString();
    }
    static const int known[][2] = {{1, 1}, {4, 3}, {3, 2}, {16, 10}, {16, 9}, {21, 9}, {5, 4}, {3, 4}, {2, 3}, {10, 16}, {9, 16}};
    const double ratio = double(width) / height;
    for (const auto &k : known) {
        if (std::abs(ratio - double(k[0]) / k[1]) < 0.012 * ratio) {
            return QStringLiteral("%1:%2").arg(k[0]).arg(k[1]);
        }
    }
    return QStringLiteral("%1:1").arg(QLocale().toString(ratio, 'f', 2));
}

QString shortDate(const QDate &date)
{
    const QString format = date.year() == QDate::currentDate().year() ? QStringLiteral("d MMM") : QStringLiteral("d MMM yy");
    return QLocale().toString(date, format);
}

qint64 countWords(QStringView text)
{
    qint64 words = 0;
    bool inWord = false;
    for (const QChar c : text) {
        const bool letter = !c.isSpace();
        if (letter && !inWord) {
            ++words;
        }
        inWord = letter;
    }
    return words;
}

// the entries of a ZIP archive, from its central directory (ZIP64 included): no decompression, a few reads
bool zipContents(QFile &file, qint64 fileSize, qint64 *files, qint64 *folders, qint64 *unpacked, const QString &prefix = QString(), int *matching = nullptr,
                 QList<NgFileFacts::Entry> *top = nullptr)
{
    if (fileSize < 22 || !file.isOpen()) {
        return false;
    }
    auto u16 = [](const char *p) {
        return quint64(uchar(p[0])) | quint64(uchar(p[1])) << 8;
    };
    auto u32 = [&u16](const char *p) {
        return u16(p) | u16(p + 2) << 16;
    };
    auto u64 = [&u32](const char *p) {
        return u32(p) | u32(p + 4) << 32;
    };
    const qint64 tail = qMin<qint64>(fileSize, 22 + 65535 + 20);
    file.seek(fileSize - tail);
    const QByteArray end = file.read(tail);
    const int eocd = end.lastIndexOf(QByteArray("PK\x05\x06", 4));
    if (eocd < 0 || eocd + 22 > end.size()) {
        return false;
    }
    const char *d = end.constData() + eocd;
    quint64 count = u16(d + 10), cdSize = u32(d + 12), cdOffset = u32(d + 16);
    if ((count == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF) && eocd >= 20 && end.mid(eocd - 20, 4) == QByteArray("PK\x06\x07", 4)) {
        file.seek(qint64(u64(end.constData() + eocd - 20 + 8)));
        const QByteArray z = file.read(56);
        if (z.size() == 56 && z.startsWith(QByteArray("PK\x06\x06", 4))) {
            count = u64(z.constData() + 32);
            cdSize = u64(z.constData() + 40);
            cdOffset = u64(z.constData() + 48);
        }
    }
    if (cdSize > 64 * 1024 * 1024 || qint64(cdOffset + cdSize) > fileSize) {
        return false;
    }
    file.seek(qint64(cdOffset));
    const QByteArray cd = file.read(qint64(cdSize));
    if (quint64(cd.size()) != cdSize) {
        return false;
    }
    *files = *folders = *unpacked = 0;
    qsizetype pos = 0;
    while (pos + 46 <= cd.size() && cd.mid(pos, 4) == QByteArray("PK\x01\x02", 4)) {
        const char *p = cd.constData() + pos;
        quint64 size = u32(p + 24);
        const qsizetype nameLength = qsizetype(u16(p + 28)), extraLength = qsizetype(u16(p + 30)), commentLength = qsizetype(u16(p + 32));
        if (pos + 46 + nameLength + extraLength > cd.size()) {
            break;
        }
        if (size == 0xFFFFFFFF) {
            // the real size is in the ZIP64 extra field
            qsizetype e = pos + 46 + nameLength;
            const qsizetype extraEnd = e + extraLength;
            while (e + 4 <= extraEnd) {
                const quint64 id = u16(cd.constData() + e), length = u16(cd.constData() + e + 2);
                if (id == 1 && length >= 8) {
                    size = u64(cd.constData() + e + 4);
                    break;
                }
                e += 4 + qsizetype(length);
            }
        }
        const bool folder = nameLength > 0 && cd.at(pos + 46 + nameLength - 1) == '/';
        if (top) {
            // the first part of the path: a folder at the top (with what is under it), or a file there
            const QString name = QString::fromUtf8(cd.constData() + pos + 46, nameLength);
            const int slash = name.indexOf(QLatin1Char('/'));
            const QString head = slash < 0 ? name : name.left(slash + 1);
            auto it = std::find_if(top->begin(), top->end(), [&head](const NgFileFacts::Entry &e) {
                return e.name == head;
            });
            if (it == top->end() && top->size() < 400) {
                top->append({head, 0, 0});
                it = top->end() - 1;
            }
            if (it != top->end() && !folder) {
                it->size += qint64(size);
                if (slash >= 0) {
                    ++it->count;
                }
            }
        }
        if (matching && !folder && QLatin1String(cd.constData() + pos + 46, nameLength).startsWith(prefix)) {
            ++*matching;
        }
        if (folder) {
            ++*folders;
        } else {
            ++*files;
            *unpacked += qint64(size);
        }
        pos += 46 + nameLength + extraLength + commentLength;
    }
    Q_UNUSED(count)
    return *files + *folders > 0;
}

// how many entries of a ZIP archive (an office file) start with @p prefix; 0 if it is not one
int zipEntries(QFile &file, qint64 fileSize, const QString &prefix)
{
    qint64 files = 0, folders = 0, unpacked = 0;
    int matching = 0;
    return zipContents(file, fileSize, &files, &folders, &unpacked, prefix, &matching) ? matching : 0;
}

QString categoryLabel(NgKind::Category category, int count, bool audio)
{
    switch (category) {
    case NgKind::Folder:
        return plural(count, "folder", "folders", "cartella", "cartelle");
    case NgKind::Image:
        return plural(count, "image", "images", "immagine", "immagini");
    case NgKind::Document:
        return plural(count, "document", "documents", "documento", "documenti");
    case NgKind::Sheet:
        return plural(count, "sheet", "sheets", "foglio", "fogli");
    case NgKind::Archive:
        return plural(count, "archive", "archives", "archivio", "archivi");
    case NgKind::Media:
        return audio ? QStringLiteral("audio") : QStringLiteral("video");
    case NgKind::Data:
        return plural(count, "code file", "code files", "file di codice", "file di codice");
    case NgKind::Package:
        return plural(count, "package", "packages", "pacchetto", "pacchetti");
    default:
        return plural(count, "other", "others", "altro", "altri");
    }
}

void folderFacts(const QString &path, NgFileFacts *out)
{
    // the kinds of what it holds and what changed last, from the folder itself (not its subfolders); a huge
    // folder is not read to the end
    static const QStringList audioSuffixes{QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("ogg"), QStringLiteral("oga"), QStringLiteral("opus"),
                                           QStringLiteral("wav"), QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("wma"), QStringLiteral("mka"),
                                           QStringLiteral("ape"), QStringLiteral("aiff"), QStringLiteral("aif"), QStringLiteral("mid"), QStringLiteral("midi")};
    struct Tally {
        int count = 0;
        NgKind::Category category = NgKind::Other;
        bool audio = false;
        QString sigla; // set: shown by its own type ("8 PDF")
        QColor colour;
    };
    QHash<QString, Tally> parts;
    QHash<QString, int> innerTags;
    QStringList subfolders;
    QDirIterator it(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System);
    int seen = 0;
    while (it.hasNext() && seen < 5000) {
        it.next();
        ++seen;
        const QFileInfo info = it.fileInfo();
        const QString name = info.fileName();
        const QDateTime when = info.lastModified();
        if (when.isValid() && (!out->lastWhen.isValid() || when > out->lastWhen)) {
            out->lastWhen = when;
            out->lastName = name;
        }
        const NgKind kind = ngKindFor(name, info.isDir());
        const bool audio = kind.category == NgKind::Media && audioSuffixes.contains(info.suffix().toLower());
        // documents by their own type when it has a colour of its own (PDF, slides); the rest by category
        const bool own = kind.category == NgKind::Document && kind.tint != ngCategoryTint(NgKind::Document);
        const QString key = own ? QString(QLatin1Char('#') + kind.sigla) : QString(QString::number(int(kind.category)) + (audio ? QStringLiteral("a") : QString()));
        Tally &tally = parts[key];
        if (tally.count == 0) {
            tally.category = kind.category;
            tally.audio = audio;
            tally.sigla = own ? kind.sigla : QString();
            tally.colour = own ? kind.tint : audio ? QColor(214, 140, 214) : ngCategoryTint(kind.category);
        }
        ++tally.count;
        // the tags of what is inside (a subfolder: its own, and those of what it holds, below)
        for (const QString &tag : KFileMetaData::UserMetaData(info.filePath()).tags()) {
            ++innerTags[tag];
        }
        if (info.isDir() && !info.isSymLink() && subfolders.size() < 60) {
            subfolders.append(info.filePath());
        }
    }
    // one level down, a few thousand entries at most: a tagged file in a subfolder shows on the folder too
    int below = 0;
    for (const QString &sub : std::as_const(subfolders)) {
        QDirIterator inner(sub, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
        while (inner.hasNext() && below < 3000) {
            inner.next();
            ++below;
            for (const QString &tag : KFileMetaData::UserMetaData(inner.filePath()).tags()) {
                ++innerTags[tag];
            }
        }
    }
    for (auto it = innerTags.cbegin(); it != innerTags.cend(); ++it) {
        out->innerTags.append({it.key(), it.value()});
    }
    std::sort(out->innerTags.begin(), out->innerTags.end(), [](const std::pair<QString, int> &a, const std::pair<QString, int> &b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    for (const Tally &tally : std::as_const(parts)) {
        NgMixPart part;
        part.colour = tally.colour;
        part.count = tally.count;
        part.label = number(tally.count) + QLatin1Char(' ') + (tally.sigla.isEmpty() ? categoryLabel(tally.category, tally.count, tally.audio) : tally.sigla);
        out->mix.append(part);
    }
    std::sort(out->mix.begin(), out->mix.end(), [](const NgMixPart &a, const NgMixPart &b) {
        return a.count > b.count;
    });
}

NgFileFacts readFacts(const QString &path, const QString &mime, bool isDir, qint64 size)
{
    NgFileFacts out;
    const KFileMetaData::UserMetaData user(path);
    const QUrl origin = user.originUrl();
    if (origin.isValid() && !origin.host().isEmpty()) {
        out.origin = origin.host().startsWith(QLatin1String("www.")) ? origin.host().mid(4) : origin.host();
    }
    out.tags = user.tags();
    out.rating = user.rating();
    out.madeFrom = user.attribute(QStringLiteral("dolphin-ng.made-from"));
    out.madeBy = user.attribute(QStringLiteral("dolphin-ng.made-by"));
    if (isDir) {
        folderFacts(path, &out);
        return out;
    }

    const QString name = QFileInfo(path).fileName();
    const NgKind kind = ngKindFor(name, false, mime);
    // dolphin-ng: a text type says only that the file is text, and every text type maps to a document: which kind of
    // text it is (code, a log, a document) is what the name tells, so the contents are read by that. A type that is
    // not text keeps its say (a PDF named .log is still read as a document).
    const NgKind nameKind = ngKindFor(name, false);
    const NgKind &howRead = mime.startsWith(QLatin1String("text/")) ? nameKind : kind;
    const bool image = mime.startsWith(QLatin1String("image/"));
    const bool video = mime.startsWith(QLatin1String("video/"));
    const bool audio = mime.startsWith(QLatin1String("audio/"));
    const bool document = !image && !video && !audio && (howRead.category == NgKind::Document || howRead.category == NgKind::Sheet);
    const bool text = !document && (mime.startsWith(QLatin1String("text/")) || howRead.category == NgKind::Data);
    auto add = [&out](const QString &value, const QString &word) {
        if (!value.isEmpty() && out.facts.count() < 3) {
            out.facts.append({value, word});
        }
    };

    KFileMetaData::PropertyMultiMap props;
    QString plain;
    // dolphin-ng: open the object that is actually handed to the readers, not only the listing snapshot. Validate
    // the opened descriptor as a regular file and use its real size for the caps below, so a file replaced after the
    // listing or content classification cannot feed an extractor/image reader an object larger than the gate.
    QFile dataFile;
    bool regular = false;
    qint64 actualSize = -1;
#if defined(Q_OS_UNIX)
    // Open without blocking first: a FIFO without a writer would park the worker before fstat could reject it.
    const QByteArray encodedPath = QFile::encodeName(path);
    int fd;
    do {
        fd = ::open(encodedPath.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    } while (fd < 0 && errno == EINTR);
    if (fd >= 0) {
        struct stat status;
        if (::fstat(fd, &status) == 0 && S_ISREG(status.st_mode)) {
            if (dataFile.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
                regular = true;
                actualSize = qint64(status.st_size);
            } else {
                ::close(fd);
            }
        } else {
            ::close(fd);
        }
    }
#else
    dataFile.setFileName(path);
    if (QFileInfo(path).isFile() && dataFile.open(QIODevice::ReadOnly) && !dataFile.isSequential()) {
        regular = true;
        actualSize = dataFile.size();
    }
#endif
    if (!regular) {
        dataFile.close();
    }
    // dolphin-ng: the type can come from the contents, so a downloaded file can select an extractor or image reader
    // the user did not open. Bound what is handed to them: only the classes above, and only up to a size that is
    // reasonable for that class (a document is read for its text at most 64 MiB, media headers up to 512 MiB).
    const qint64 bytes = regular ? actualSize : (size > 0 ? size : QFileInfo(path).size());
    const qint64 maxExtract = image ? 128LL * 1024 * 1024 : (video || audio) ? 512LL * 1024 * 1024 : document ? 64LL * 1024 * 1024 : 0;
    // B13.3 residual: these caps bound the input handed to extractors and image readers, not the CPU time or memory
    // a parser may spend on it; a crafted file under the cap can still be expensive. There is no separate parser
    // work budget here (tracked as a residual risk in the Task B/F notes).
    const bool canExtract = regular && bytes >= 0 && (image || video || audio || document) && bytes <= maxExtract;
    if (canExtract) {
        // one extraction at a time: exiv2 (photos) and the XMP toolkit under it keep global state that is not safe to set up
        // or use from two threads at once, and the pool has two: two pictures read together crashed Dolphin
        static QMutex extracting;
        const QMutexLocker lock(&extracting);
        thread_local KFileMetaData::ExtractorCollection collection;
        // the text only of documents of a reasonable size: it is what the words are counted on
        const bool wantText = document && bytes < 24 * 1024 * 1024;
        KFileMetaData::SimpleExtractionResult result(path, mime,
                                                     wantText ? KFileMetaData::ExtractionResult::Flags(KFileMetaData::ExtractionResult::ExtractMetaData
                                                                                                      | KFileMetaData::ExtractionResult::ExtractPlainText)
                                                              : KFileMetaData::ExtractionResult::Flags(KFileMetaData::ExtractionResult::ExtractMetaData));
        const QList<KFileMetaData::Extractor *> extractors = collection.fetchExtractors(mime);
        auto stillBounded = [&]() {
#if defined(Q_OS_UNIX)
            struct stat now;
            return ::stat(QFile::encodeName(path).constData(), &now) == 0 && S_ISREG(now.st_mode) && qint64(now.st_size) == bytes && bytes <= maxExtract;
#else
            const QFileInfo now(path);
            return now.isFile() && now.size() == bytes && bytes <= maxExtract;
#endif
        };
        for (KFileMetaData::Extractor *extractor : extractors) {
            if (!stillBounded()) {
                break; // changed after validation: do not hand a larger object to the extractor
            }
            extractor->extract(&result);
            if (!result.properties().isEmpty()) {
                break; // the first that knows the type
            }
        }
        props = result.properties();
        plain = result.text();
    }
    auto prop = [&props](Property p) {
        return props.value(p);
    };

    if (image) {
        int width = prop(Property::Width).toInt(), height = prop(Property::Height).toInt();
        if ((width <= 0 || height <= 0) && canExtract) {
            dataFile.seek(0);
            QImageReader reader(&dataFile);
            const QSize pixels = reader.size();
            width = pixels.width();
            height = pixels.height();
        }
        if (width > 0 && height > 0) {
            const double mp = double(width) * height / 1e6;
            add(QStringLiteral("%1×%2").arg(width).arg(height),
                mp >= 1 ? ngTr("%1 megapixel", "%1 megapixel").arg(QLocale().toString(mp, 'f', mp < 10 ? 1 : 0)) : ngTr("pixels", "pixel"));
        }
        QDateTime taken = prop(Property::PhotoDateTimeOriginal).toDateTime();
        if (!taken.isValid()) {
            taken = prop(Property::ImageDateTime).toDateTime();
        }
        if (taken.isValid()) {
            add(shortDate(taken.date()), ngTr("taken", "scattata"));
        }
        const double fNumber = prop(Property::PhotoFNumber).toDouble();
        if (fNumber > 0) {
            QStringList exposure;
            const double time = prop(Property::PhotoExposureTime).toDouble();
            if (time > 0) {
                exposure << (time < 1 ? QStringLiteral("1/%1 s").arg(qRound(1 / time)) : QStringLiteral("%1 s").arg(QLocale().toString(time, 'g', 3)));
            }
            if (prop(Property::PhotoISOSpeedRatings).toInt() > 0) {
                exposure << QStringLiteral("ISO %1").arg(prop(Property::PhotoISOSpeedRatings).toInt());
            }
            add(QStringLiteral("f/%1").arg(QLocale().toString(fNumber, 'g', 2)), exposure.isEmpty() ? ngTr("aperture", "apertura") : exposure.join(QStringLiteral(" · ")));
        }
        add(aspect(width, height), ngTr("aspect ratio", "proporzioni"));
        out.bar = NgFileFacts::Photo;
        out.detail.insert(QStringLiteral("width"), width);
        out.detail.insert(QStringLiteral("height"), height);
        if (taken.isValid()) {
            out.detail.insert(QStringLiteral("taken"), taken);
        }
        if (fNumber > 0) {
            out.detail.insert(QStringLiteral("fnumber"), QStringLiteral("f/%1").arg(QLocale().toString(fNumber, 'g', 2)));
            const double time = prop(Property::PhotoExposureTime).toDouble();
            if (time > 0) {
                out.detail.insert(QStringLiteral("shutter"), time < 1 ? QStringLiteral("1/%1").arg(qRound(1 / time)) : QStringLiteral("%1\"").arg(QLocale().toString(time, 'g', 3)));
            }
            if (prop(Property::PhotoISOSpeedRatings).toInt() > 0) {
                out.detail.insert(QStringLiteral("iso"), prop(Property::PhotoISOSpeedRatings).toInt());
            }
        }
        if (const double focal = prop(Property::PhotoFocalLength).toDouble(); focal > 0) {
            out.detail.insert(QStringLiteral("focal"), QStringLiteral("%1 mm").arg(QLocale().toString(focal, 'g', 3)));
        }
        const QString make = prop(Property::Manufacturer).toString().trimmed();
        QString model = prop(Property::Model).toString().trimmed();
        if (!make.isEmpty() && !model.startsWith(make.section(QLatin1Char(' '), 0, 0), Qt::CaseInsensitive)) {
            model = make.section(QLatin1Char(' '), 0, 0) + QLatin1Char(' ') + model;
        }
        if (!model.trimmed().isEmpty()) {
            out.whoKind = NgFileFacts::Camera;
            out.who = model.trimmed();
        }
    } else if (video || audio) {
        const double seconds = prop(Property::Duration).toDouble();
        if (seconds > 0) {
            add(duration(seconds), ngTr("duration", "durata"));
        }
        out.bar = video ? NgFileFacts::Video : NgFileFacts::Audio;
        if (seconds > 0) {
            out.detail.insert(QStringLiteral("duration"), seconds);
        }
        if (video) {
            const int width = prop(Property::Width).toInt(), height = prop(Property::Height).toInt();
            const double fps = prop(Property::FrameRate).toDouble();
            out.detail.insert(QStringLiteral("width"), width);
            out.detail.insert(QStringLiteral("height"), height);
            if (fps > 0) {
                out.detail.insert(QStringLiteral("fps"), fps);
            }
            if (prop(Property::BitRate).toLongLong() > 0) {
                out.detail.insert(QStringLiteral("bitrate"), prop(Property::BitRate).toLongLong());
            }
            if (height > 0) {
                const bool common = width * 9 == height * 16 && (height == 480 || height == 720 || height == 1080 || height == 1440 || height == 2160);
                add(common ? (height == 2160 ? QStringLiteral("4K") : QStringLiteral("%1p").arg(height)) : QStringLiteral("%1×%2").arg(width).arg(height),
                    fps > 0 ? QStringLiteral("%1 fps").arg(QLocale().toString(fps, 'g', 3)) : aspect(width, height));
            }
            const qint64 bitRate = prop(Property::BitRate).toLongLong();
            if (bitRate > 0) {
                add(QStringLiteral("%1 Mbit/s").arg(QLocale().toString(bitRate / 1e6, 'f', 1)), ngTr("bit rate", "bit rate"));
            }
            add(aspect(width, height), ngTr("aspect ratio", "proporzioni"));
        } else {
            const int sampleRate = prop(Property::SampleRate).toInt();
            const int bitRate = prop(Property::BitRate).toInt();
            const int channels = prop(Property::Channels).toInt();
            out.detail.insert(QStringLiteral("sampleRate"), sampleRate);
            out.detail.insert(QStringLiteral("bitrate"), bitRate);
            out.detail.insert(QStringLiteral("channels"), channels);
            out.detail.insert(QStringLiteral("title"), prop(Property::Title).toString().trimmed());
            const QString channelWord = channels == 1 ? ngTr("mono", "mono") : channels == 2 ? ngTr("stereo", "stereo") : channels > 2 ? ngTrn(channels, "%1 channel", "%1 channels", "%1 canale", "%1 canali").arg(channels) : QString();
            if (sampleRate > 0) {
                const QString kHz = QStringLiteral("%1 kHz").arg(QLocale().toString(sampleRate / 1000.0, 'g', 3));
                add(kHz, bitRate > 0 ? QStringLiteral("%1 kbit/s").arg(qRound(bitRate / (bitRate > 10000 ? 1000.0 : 1.0))) : channelWord);
            }
            const int track = prop(Property::TrackNumber).toInt();
            if (track > 0) {
                add(QString::number(track), ngTr("track", "traccia"));
            }
            const int year = prop(Property::ReleaseYear).toInt();
            if (year > 0) {
                add(QString::number(year), ngTr("year", "anno"));
            }
                QString artist = prop(Property::Artist).toString();
            if (artist.isEmpty()) {
                artist = prop(Property::AlbumArtist).toString();
            }
            const QString album = prop(Property::Album).toString();
            out.detail.insert(QStringLiteral("artist"), artist.trimmed());
            out.detail.insert(QStringLiteral("album"), album.trimmed());
            QStringList who;
            if (!artist.isEmpty()) {
                who << artist;
            }
            if (!album.isEmpty()) {
                who << album;
            }
            if (!who.isEmpty()) {
                out.whoKind = NgFileFacts::Artist;
                out.who = who.join(QStringLiteral(" · "));
            }
        }
    } else if (document) {
        if (kind.category == NgKind::Sheet && regular) {
            const int sheets = zipEntries(dataFile, bytes, QStringLiteral("xl/worksheets/sheet"));
            if (sheets > 0) {
                add(number(sheets), plural(sheets, "sheet", "sheets", "foglio", "fogli"));
            }
        }
        const int pages = prop(Property::PageCount).toInt();
        if (pages > 0) {
            add(number(pages), plural(pages, "page", "pages", "pagina", "pagine"));
        }
        out.bar = NgFileFacts::Pages;
        out.detail.insert(QStringLiteral("pages"), pages);
        qint64 words = prop(Property::WordCount).toLongLong();
        if (words <= 0 && !plain.isEmpty()) {
            words = countWords(plain);
        }
        if (words > 0 && kind.category == NgKind::Document) { // the words of a spreadsheet say little
            add(number(words), plural(words, "word", "words", "parola", "parole"));
            if (kind.category == NgKind::Document) {
                add(ngTr("%1 min", "%1 min").arg(qMax<qint64>(1, qRound64(words / 230.0))), ngTr("to read", "di lettura"));
            }
            out.detail.insert(QStringLiteral("words"), words);
            out.detail.insert(QStringLiteral("minutes"), qMax<qint64>(1, qRound64(words / 230.0)));
        }
        const qint64 lines = prop(Property::LineCount).toLongLong();
        if (lines > 0) {
            add(number(lines), plural(lines, "line", "lines", "riga", "righe"));
        }
        const QString author = prop(Property::Author).toString().trimmed();
        // "LibreOffice/26.2.7.3$Linux_X86_64 LibreOffice_project/..." -> "LibreOffice 26.2.7.3"
        QString generator = prop(Property::Generator).toString().section(QLatin1Char('$'), 0, 0);
        generator.remove(QRegularExpression(QStringLiteral("\\s*\\(.*$")));
        generator = generator.replace(QLatin1Char('/'), QLatin1Char(' ')).trimmed();
        if (!author.isEmpty()) {
            out.whoKind = NgFileFacts::Author;
            out.who = author;
        } else if (!generator.isEmpty()) {
            out.whoKind = NgFileFacts::Program;
            out.who = generator;
        }
    } else if (text && regular && bytes < 4 * 1024 * 1024) {
        dataFile.seek(0);
        {
            const QByteArray data = dataFile.read(qMin<qint64>(bytes, 4LL * 1024 * 1024));
            const bool binary = data.contains('\0');
            if (!binary) {
                const qint64 lines = data.count('\n') + ((!data.isEmpty() && !data.endsWith('\n')) ? 1 : 0);
                add(number(lines), plural(lines, "line", "lines", "riga", "righe"));
                QStringDecoder decoder(QStringDecoder::Utf8);
                const QString decoded = decoder(data);
                add(number(countWords(decoded)), ngTr("words", "parole"));
                bool ascii = true;
                for (const char c : data) {
                    if (uchar(c) >= 0x80) {
                        ascii = false;
                        break;
                    }
                }
                add(decoder.hasError() ? QStringLiteral("8-bit") : ascii ? QStringLiteral("ASCII") : QStringLiteral("UTF-8"), ngTr("encoding", "codifica"));
                // the editor's status line: language, lines, encoding, line ends, indentation
                out.bar = NgFileFacts::Code;
                out.detail.insert(QStringLiteral("lines"), lines);
                out.detail.insert(QStringLiteral("encoding"), decoder.hasError() ? QStringLiteral("8-bit") : QStringLiteral("UTF-8"));
                out.detail.insert(QStringLiteral("eol"), data.contains("\r\n") ? QStringLiteral("CRLF") : QStringLiteral("LF"));
                int tabs = 0, two = 0, four = 0;
                for (const QByteArray &line : data.left(64 * 1024).split('\n')) {
                    if (line.startsWith('\t')) {
                        ++tabs;
                    } else if (line.startsWith("    ")) {
                        ++four;
                    } else if (line.startsWith("  ") && !line.startsWith("   ")) {
                        ++two;
                    }
                }
                if (tabs + two + four > 0) {
                    out.detail.insert(QStringLiteral("indent"), tabs >= two && tabs >= four ? ngTr("tabs", "tabulazioni") : four >= two ? ngTr("4 spaces", "4 spazi") : ngTr("2 spaces", "2 spazi"));
                }
                out.detail.insert(QStringLiteral("language"), ngLanguageName(name, mime));
            }
        }
    } else if (kind.category == NgKind::Archive || kind.category == NgKind::Package) {
        qint64 files = 0, folders = 0, unpacked = 0;
        QList<NgFileFacts::Entry> top;
        if (regular && zipContents(dataFile, bytes, &files, &folders, &unpacked, QString(), nullptr, &top)) {
            out.bar = NgFileFacts::Archive;
            out.detail.insert(QStringLiteral("files"), files);
            out.detail.insert(QStringLiteral("folders"), folders);
            out.detail.insert(QStringLiteral("unpacked"), unpacked);
            out.detail.insert(QStringLiteral("packed"), bytes);
            std::sort(top.begin(), top.end(), [](const NgFileFacts::Entry &a, const NgFileFacts::Entry &b) {
                const bool fa = a.name.endsWith(QLatin1Char('/')), fb = b.name.endsWith(QLatin1Char('/'));
                return fa != fb ? fa : a.size > b.size;
            });
            out.entries = top.mid(0, 8);
            add(number(files), plural(files, "file", "files", "file", "file"));
            if (unpacked > 0) {
                add(KIO::convertSize(KIO::filesize_t(unpacked)), ngTr("unpacked", "scompattato"));
                if (unpacked > bytes) {
                    add(QStringLiteral("%1 %").arg(qRound(100.0 * (unpacked - bytes) / unpacked)), ngTr("saved", "risparmiato"));
                }
            }
            if (folders > 0) {
                add(number(folders), plural(folders, "folder", "folders", "cartella", "cartelle"));
            }
        }
    }
    // room left: what the file system knows
    out.ownFacts = out.facts.count();
    add(KIO::convertSize(KIO::filesize_t(qMax<qint64>(0, bytes))), ngTr("size", "dimensione"));
    add(kind.sigla, ngTr("format", "formato"));
    return out;
}
} // namespace

QString ngContentText(const NgFileFacts &facts, QString *sortKey, QString *group)
{
    auto heading = [group](const QString &text) {
        if (group) {
            *group = text.isEmpty() ? text : text.left(1).toUpper() + text.mid(1);
        }
    };
    auto pad = [](double amount) {
        return QStringLiteral("%1").arg(qint64(std::llround(qMax(0.0, amount))), 15, 10, QLatin1Char('0'));
    };
    if (!facts.mix.isEmpty()) {
        int total = 0;
        QStringList parts;
        for (const NgMixPart &part : facts.mix) {
            total += part.count;
            if (parts.count() < 2) {
                parts << part.label;
            }
        }
        if (sortKey) {
            *sortKey = QStringLiteral("0|") + pad(total);
        }
        heading(ngTr("Folders", "Cartelle"));
        return parts.join(QStringLiteral(" · "));
    }
    if (facts.ownFacts <= 0 || facts.facts.isEmpty()) {
        if (sortKey) {
            sortKey->clear();
        }
        heading(ngTr("Other", "Altro"));
        return QString();
    }
    const NgFact &fact = facts.facts.constFirst();
    const QString &value = fact.value;
    QString unit;
    double amount = 0;
    QString text;
    static const QRegularExpression digitsOnly(QStringLiteral("^[\\d\\s.,'\\x{00A0}\\x{202F}]+$"));
    if (value.contains(QLatin1Char(':'))) {
        // a duration: h:mm:ss or m:ss
        unit = QStringLiteral("2time");
        for (const QString &part : value.split(QLatin1Char(':'))) {
            amount = amount * 60 + part.toDouble();
        }
        text = value;
        heading(ngTr("Duration", "Durata"));
    } else if (value.contains(QChar(0x00D7))) {
        // pixels: width×height
        unit = QStringLiteral("3pixels");
        const QStringList sides = value.split(QChar(0x00D7));
        amount = sides.value(0).toDouble() * sides.value(1).toDouble();
        text = value;
        heading(ngTr("Pixels", "Pixel"));
    } else if (value == QLatin1String("4K") || value.endsWith(QLatin1Char('p'))) {
        unit = QStringLiteral("3pixels");
        const double height = value == QLatin1String("4K") ? 2160 : value.chopped(1).toDouble();
        amount = height * height * 16 / 9;
        text = value;
        heading(ngTr("Pixels", "Pixel"));
    } else if (digitsOnly.match(value).hasMatch()) {
        // a count: its word says of what, in the singular or the plural ("1 page", "24 pages")
        struct Counted {
            const char *stems; // the first letters of the word, in English and Italian, singular and plural
            const char *one, *english, *italian;
        };
        static const Counted counted[] = {{"page|pagi", NG_TEXTS("page", "pages"), "pagine"},
                                          {"word|paro", NG_TEXTS("word", "words"), "parole"},
                                          {"shee|fogl", NG_TEXTS("sheet", "sheets"), "fogli"},
                                          {"line|riga|righ", NG_TEXTS("line", "lines"), "righe"},
                                          {"file", NG_TEXTS("file", "files"), "file"}};
        const QString stem = fact.word.left(4).toLower();
        unit = QStringLiteral("1") + stem;
        QString plural = fact.word;
        const qint64 number = QString(value).remove(QRegularExpression(QStringLiteral("\\D"))).toLongLong();
        for (const Counted &c : counted) {
            // (in another language: the word itself, in the form its number asks for)
            if (QString::fromLatin1(c.stems).split(QLatin1Char('|')).contains(stem) || fact.word == ngTrn(number, c.one, c.english, c.italian, c.italian)) {
                unit = QStringLiteral("1") + QString::fromLatin1(c.english);
                plural = ngTrn(1000, c.one, c.english, c.italian, c.italian);
                break;
            }
        }
        QString digits = value;
        digits.remove(QRegularExpression(QStringLiteral("\\D")));
        amount = digits.toDouble();
        text = value + QLatin1Char(' ') + fact.word;
        heading(plural);
    } else {
        unit = QStringLiteral("4") + fact.word.left(4).toLower();
        text = value + QLatin1Char(' ') + fact.word;
        heading(fact.word);
    }
    if (sortKey) {
        *sortKey = unit + QLatin1Char('|') + pad(amount);
    }
    return text;
}

NgFacts *NgFacts::instance()
{
    static NgFacts *facts = new NgFacts();
    return facts;
}

void NgFacts::forget(const QString &path)
{
    auto outer = m_cache.find(path);
    if (outer == m_cache.end()) {
        return;
    }
    for (auto inner = outer->begin(); inner != outer->end(); ++inner) {
        if (inner->token) {
            *inner->token = true; // a read in flight drops its answer
        }
        if (!inner->pending) {
            --m_doneCount;
        }
    }
    m_cacheCount -= outer->size();
    m_cache.erase(outer);
    Q_EMIT changed(path); // a card showing these facts lays them out again (and asks for the new version)
}

void NgFacts::attributesChanged(const QString &path)
{
    // dolphin-ng: every reading of the file goes, whatever type it was read as (nested by path: O(1) lookup)
    auto forget = [this](const QString &key) {
        auto outer = m_cache.find(key);
        if (outer == m_cache.end()) {
            return;
        }
        // a read in flight captured the old attributes: cancel it and drop every variant, as forget() does
        for (auto inner = outer->begin(); inner != outer->end(); ++inner) {
            if (inner->token) {
                *inner->token = true;
            }
            if (!inner->pending) {
                --m_doneCount;
            }
        }
        m_cacheCount -= outer->size();
        m_cache.erase(outer);
    };
    forget(path);
    Q_EMIT changed(path);
    // (and its folder's, which tells the tags inside it; the folder's own date does not change with them)
    const QString folder = QFileInfo(path).absolutePath();
    forget(folder);
    Q_EMIT changed(folder);
}

NgFacts::NgFacts(QObject *parent)
    : QObject(parent)
{
    m_pool.setMaxThreadCount(2);
    m_pool.setThreadPriority(QThread::LowPriority);
    m_pool.setExpiryTimeout(20000);
}

void NgFacts::evict()
{
    if (m_cacheCount <= 3000 || m_doneCount == 0) {
        return;
    }
    struct Ref {
        QString path;
        QString mime;
        quint64 stamp;
    };
    QList<Ref> done;
    done.reserve(m_cacheCount);
    for (auto outer = m_cache.cbegin(); outer != m_cache.cend(); ++outer) {
        for (auto inner = outer.value().cbegin(); inner != outer.value().cend(); ++inner) {
            if (!inner->pending) {
                done.append({outer.key(), inner.key(), inner->stamp});
            }
        }
    }
    std::sort(done.begin(), done.end(), [](const Ref &a, const Ref &b) {
        return a.stamp < b.stamp;
    });
    const int target = 2700; // drop a tenth at once: sorting at every insert past the cap would cost more than the cache
    for (const Ref &ref : std::as_const(done)) {
        if (m_cacheCount <= target) {
            break;
        }
        auto outer = m_cache.find(ref.path);
        if (outer == m_cache.end()) {
            continue;
        }
        auto inner = outer->find(ref.mime);
        if (inner == outer->end() || inner->pending) {
            continue;
        }
        outer->erase(inner);
        --m_cacheCount;
        --m_doneCount;
        if (outer->isEmpty()) {
            m_cache.erase(outer);
        }
    }
}

void NgFacts::dropQueued()
{
    // Bound the pending queue: keep the newest requests (LIFO), drop the oldest; a card that becomes visible again
    // asks once more when it is laid out.
    while (m_queue.size() > 4096) {
        const Queued queued = m_queue.takeFirst();
        auto outer = m_cache.find(queued.path);
        if (outer == m_cache.end()) {
            continue;
        }
        auto inner = outer->find(queued.mime);
        if (inner == outer->end() || !inner->pending || inner->token != queued.token) {
            continue;
        }
        if (inner->token) {
            *inner->token = true;
        }
        outer->erase(inner);
        --m_cacheCount;
        if (outer->isEmpty()) {
            m_cache.erase(outer);
        }
    }
}

void NgFacts::schedule()
{
    while (m_running < 2 && !m_queue.isEmpty()) {
        const Queued queued = m_queue.takeLast();
        auto outer = m_cache.find(queued.path);
        if (outer == m_cache.end()) {
            continue;
        }
        auto inner = outer->find(queued.mime);
        if (inner == outer->end() || !inner->pending || inner->token != queued.token || inner->modified != queued.modified || inner->size != queued.size) {
            continue;
        }
        const QString path = queued.path, mime = queued.mime;
        const bool isDir = queued.isDir;
        const qint64 modified = queued.modified, size = queued.size;
        const std::shared_ptr<std::atomic_bool> token = queued.token;
        ++m_running;
        m_pool.start([this, path, mime, isDir, modified, size, token]() {
            bool cancelled = *token;
            NgFileFacts facts;
            if (!cancelled) {
                facts = readFacts(path, mime, isDir, size);
            }
            cancelled = cancelled || *token;
            QMetaObject::invokeMethod(
                this,
                [this, path, mime, modified, size, facts, token, cancelled]() {
                    --m_running;
                    if (!cancelled && !*token) {
                        store(path, mime, modified, size, facts, token);
                    }
                    schedule();
                },
                Qt::QueuedConnection);
        });
    }
}

const NgFileFacts *NgFacts::facts(const QString &path, const QString &mime, bool isDir, qint64 modified, qint64 size)
{
    if (path.isEmpty()) {
        return nullptr;
    }
    // dolphin-ng: what a file holds, as one type reads it. A card asks with the type the name gives and the
    // Information panel with the one the contents gave: both are kept, so that neither throws the other's reading
    // away and sets the other reading the file again. (B10: two labels for the same version are two readings by
    // design — a PDF read as text and as a PDF can yield different facts; asking the same label again is a cache hit.)
    auto outer = m_cache.find(path);
    if (outer != m_cache.end()) {
        auto inner = outer->find(mime);
        // (facts read at a time as recent as the one asked for, or more, still hold: a folder's card asks with the
        // newest date of what it holds, the Information panel with the folder's own, and with an exact match each
        // asking threw the other's facts away and read the folder again, in a loop: the panel's "Changed last"
        // flickered)
        if (inner != outer->end() && inner->modified >= modified && inner->size == size) {
            inner->stamp = ++m_stamp;
            return inner->pending ? nullptr : &inner->facts;
        }
    }
    auto token = std::make_shared<std::atomic_bool>(false);
    if (outer == m_cache.end()) {
        outer = m_cache.insert(path, QHash<QString, Entry>());
    }
    auto inner = outer->find(mime);
    if (inner != outer->end()) {
        if (inner->token) {
            *inner->token = true;
        }
        if (!inner->pending) {
            --m_doneCount;
        }
        inner->modified = modified;
        inner->size = size;
        inner->pending = true;
        inner->facts = NgFileFacts();
        inner->stamp = ++m_stamp;
        inner->token = token;
    } else {
        Entry entry;
        entry.modified = modified;
        entry.size = size;
        entry.pending = true;
        entry.stamp = ++m_stamp;
        entry.token = token;
        outer->insert(mime, entry);
        ++m_cacheCount;
    }
    evict();
    m_queue.append({path, mime, isDir, modified, size, token});
    dropQueued();
    schedule();
    return nullptr;
}

void NgFacts::store(const QString &path,
                    const QString &mime,
                    qint64 modified,
                    qint64 size,
                    const NgFileFacts &facts,
                    const std::shared_ptr<std::atomic_bool> &token)
{
    auto outer = m_cache.find(path);
    if (outer == m_cache.end()) {
        return;
    }
    auto inner = outer->find(mime);
    if (inner == outer->end() || inner->modified != modified || inner->size != size || inner->token != token || !inner->pending) {
        return; // changed meanwhile: a newer read is on its way
    }
    evict(); // (while this entry is still pending: it is not the one evicted just as it arrives)
    outer = m_cache.find(path);
    if (outer == m_cache.end()) {
        return;
    }
    inner = outer->find(mime);
    if (inner == outer->end() || inner->token != token || !inner->pending) {
        return;
    }
    inner->pending = false;
    inner->facts = facts;
    inner->token.reset();
    ++m_doneCount;
    Q_EMIT ready(path);
}

static constexpr qint64 NgContentHeadBytes = 64 * 1024;
static constexpr int NgContentReadTimeoutMs = 5000;
static constexpr int NgContentRetryDelayMs = 30 * 1000; // base backoff for a dropped/failed read
static constexpr int NgContentRetryMaxMs = 30 * 60 * 1000; // cap for a failed read
static constexpr int NgContentMaxAutoRetries = 5; // automatic retries of an unreadable version; an explicit request still works

static int ngContentRetryDelayMs(const QString &path, int failures)
{
    // Tests shorten the delay through this hook; production keeps the constants above.
    const bool testDelay = qEnvironmentVariableIsSet("DOLPHIN_NG_TEST_CONTENT_RETRY_MS");
    const int base = testDelay ? qMax(1, qEnvironmentVariableIntValue("DOLPHIN_NG_TEST_CONTENT_RETRY_MS")) : NgContentRetryDelayMs;
    const int max = testDelay ? base * 64 : NgContentRetryMaxMs;
    const int shift = qMin(failures - 1, 4);
    const int jitter = testDelay ? int(qHash(path) % quint32(base)) : int(qHash(path) % 1000);
    return qMin(base * (1 << shift) + jitter, max);
}

static bool ngContentCancelled(const std::shared_ptr<std::atomic_bool> &token)
{
    return token && token->load(std::memory_order_relaxed);
}

// A listing may give milliseconds (UDS_MODIFICATION_TIME_NS_OFFSET) or only whole seconds (KIO < 6.24, or a worker
// without the offset). Validate at the precision the request key carries: an exact millisecond key must match
// exactly, a whole-second key matches any time in that second.
static bool ngContentModifiedMatches(qint64 expectedModified, qint64 actualModified)
{
    if (expectedModified <= 0) {
        return true;
    }
    if (expectedModified % 1000 == 0) {
        return actualModified >= expectedModified && actualModified < expectedModified + 1000;
    }
    return actualModified == expectedModified;
}

#if defined(Q_OS_UNIX)
static qint64 ngStatModifiedMs(const struct stat &status)
{
#if defined(Q_OS_DARWIN) || defined(Q_OS_FREEBSD) || defined(Q_OS_NETBSD) || defined(Q_OS_OPENBSD)
    return qint64(status.st_mtimespec.tv_sec) * 1000 + qint64(status.st_mtimespec.tv_nsec) / 1000000;
#else
    return qint64(status.st_mtim.tv_sec) * 1000 + qint64(status.st_mtim.tv_nsec) / 1000000;
#endif
}
#endif

// dolphin-ng: the type a file's contents tell. QMimeDatabase::mimeTypeForFile(MatchContent) would hold the database
// mutex while reading the file (and two workers would serialise behind slow I/O); read a bounded head ourselves and
// let the database look at bytes only. 64 KiB covers the signatures Qt checks, including the ISO one at 0x8001.
//
// B3: the path is opened first and the opened descriptor is validated (fstat: regular file only), so a FIFO, socket,
// device or directory cannot be read and the isFile()->open() TOCTOU is gone. On Unix O_NONBLOCK makes even a FIFO
// open return at once instead of parking a worker; symlinks are followed to their target, which must be regular.
// The opened object must also match the version the listing asked for (size and mtime-ms), so a replacement written
// between the listing and the open cannot publish its type under the old version. Cancellation is checked before
// open, after validation and between chunks. Slow network mounts are skipped by the caller (KFileItem::isSlow());
// a regular file on hung storage can still hold a worker in the kernel. The timeout in schedule() drops that answer
// and frees the cache entry, and a bounded spare thread (at most two abandoned reads) keeps the pool serving the
// queue; beyond that cap a hung filesystem is still bounded, not unlimited.
static QString ngContentMimeOf(const QString &path, qint64 expectedModified, qint64 expectedSize, const std::shared_ptr<std::atomic_bool> &token)
{
#if defined(Q_OS_UNIX)
    if (ngContentCancelled(token)) {
        return QString();
    }
    const QByteArray encoded = QFile::encodeName(path);
    int fd;
    do {
        fd = ::open(encoded.constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return QString();
    }
    struct stat status;
    if (::fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
        ::close(fd);
        return QString(); // (not a regular file: never read a FIFO, socket or device)
    }
    if ((expectedSize >= 0 && qint64(status.st_size) != expectedSize) || !ngContentModifiedMatches(expectedModified, ngStatModifiedMs(status))) {
        ::close(fd);
        return QString(); // (the file changed after the listing: this result does not describe the requested version)
    }
    QByteArray head;
    head.reserve(int(NgContentHeadBytes));
    char buffer[8192];
    while (head.size() < NgContentHeadBytes) {
        if (ngContentCancelled(token)) {
            ::close(fd);
            return QString();
        }
        const qint64 left = NgContentHeadBytes - head.size();
        const ssize_t got = ::read(fd, buffer, size_t(qMin<qint64>(qint64(sizeof(buffer)), left)));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (got == 0) {
            break;
        }
        head.append(buffer, int(got));
    }
    ::close(fd);
    if (ngContentCancelled(token)) {
        return QString();
    }
    thread_local QMimeDatabase database;
    const QMimeType mime = database.mimeTypeForData(head);
    return mime.isValid() ? mime.name() : QString();
#else
    if (ngContentCancelled(token)) {
        return QString();
    }
    // (the non-Unix fallback has no fstat/O_NONBLOCK: validate the opened object, not the path again, and compare
    // its size/time with the requested version)
    if (!QFileInfo(path).isFile()) {
        return QString();
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.isSequential()) {
        return QString();
    }
    if ((expectedSize >= 0 && file.size() != expectedSize)
        || !ngContentModifiedMatches(expectedModified, file.fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch())) {
        return QString();
    }
    const QByteArray head = file.read(NgContentHeadBytes);
    if (ngContentCancelled(token)) {
        return QString();
    }
    thread_local QMimeDatabase database;
    const QMimeType mime = database.mimeTypeForData(head);
    return mime.isValid() ? mime.name() : QString();
#endif
}

NgContentType *NgContentType::instance()
{
    static NgContentType *types = new NgContentType();
    return types;
}

NgContentType::NgContentType(QObject *parent)
    : QObject(parent)
{
    // two lanes normally, plus at most two spare threads for reads abandoned by the timeout below
    m_pool.setMaxThreadCount(4);
    m_pool.setThreadPriority(QThread::LowPriority);
    m_pool.setExpiryTimeout(20000);
}

QString NgContentType::known(const QString &path, qint64 modified, qint64 size) const
{
    auto it = m_cache.find(path);
    if (it == m_cache.end() || it->pending || it->modified != modified || it->size != size) {
        return QString();
    }
    it->stamp = ++m_stamp;
    return it->mime;
}

void NgContentType::evict()
{
    if (m_cacheSize <= 20000 || m_doneCount == 0) {
        return;
    }
    struct Ref {
        QString path;
        quint64 stamp;
    };
    QList<Ref> done;
    done.reserve(m_cacheSize);
    for (auto it = m_cache.cbegin(); it != m_cache.cend(); ++it) {
        if (!it->pending) {
            done.append({it.key(), it->stamp});
        }
    }
    std::sort(done.begin(), done.end(), [](const Ref &a, const Ref &b) {
        return a.stamp < b.stamp;
    });
    const int target = 18000;
    for (const Ref &ref : std::as_const(done)) {
        if (m_cacheSize <= target) {
            break;
        }
        auto it = m_cache.find(ref.path);
        if (it != m_cache.end() && !it->pending) {
            m_cache.erase(it);
            --m_cacheSize;
            --m_doneCount;
        }
    }
}

void NgContentType::schedule()
{
    // Two lanes, plus at most two spares for workers the timeout abandoned: a blocked regular file on hung storage
    // cannot hold the whole pool forever, while the total number of threads stays bounded at four.
    while (m_running < 2 + qMin(m_abandoned, 2) && !m_queue.isEmpty()) {
        const Queued queued = m_queue.takeLast();
        auto it = m_cache.find(queued.path);
        if (it == m_cache.end() || !it->pending || it->token != queued.token || it->modified != queued.modified || it->size != queued.size) {
            continue;
        }
        const QString path = queued.path;
        const qint64 modified = queued.modified, size = queued.size;
        const std::shared_ptr<std::atomic_bool> token = queued.token;
        const auto timedOut = std::make_shared<std::atomic_bool>(false);
        const auto done = std::make_shared<std::atomic_bool>(false);
        ++m_running;
        // A read that does not finish in time is dropped as a result: its entry is erased so a later layout can ask
        // again, its token cancels the late answer, and one spare thread is allowed while the worker stays stuck in
        // the kernel. Deadline accounting is per worker, not per cache entry: a refresh/forget/newer request that
        // retires the entry does not hide a still-running worker from the spare-lane count. When the worker finally
        // returns, its completion below releases the spare (unless it already completed before the deadline).
        QTimer::singleShot(NgContentReadTimeoutMs, this, [this, path, modified, size, token, timedOut, done] {
            if (done->load(std::memory_order_relaxed) || timedOut->exchange(true, std::memory_order_relaxed)) {
                return;
            }
            token->store(true, std::memory_order_relaxed);
            ++m_abandoned;
            auto it = m_cache.find(path);
            if (it != m_cache.end() && it->pending && it->token == token && it->modified == modified && it->size == size) {
                m_cache.erase(it);
                --m_cacheSize;
                scheduleRetry(path, NgContentRetryDelayMs);
            }
            schedule();
        });
        m_pool.start([this, path, modified, size, token, timedOut, done]() {
            const bool cancelled = ngContentCancelled(token);
            const QString mime = cancelled ? QString() : ngContentMimeOf(path, modified, size, token);
            const bool dropped = cancelled || ngContentCancelled(token);
            QMetaObject::invokeMethod(
                this,
                [this, path, modified, size, mime, token, timedOut, done, dropped]() {
                    done->store(true, std::memory_order_relaxed);
                    --m_running;
                    if (timedOut->load(std::memory_order_relaxed)) {
                        --m_abandoned;
                    }
                    if (!dropped && !ngContentCancelled(token)) {
                        store(path, modified, size, mime, token);
                    }
                    schedule();
                },
                Qt::QueuedConnection);
        });
    }
}

void NgContentType::request(const QString &path, qint64 modified, qint64 size)
{
    if (path.isEmpty()) {
        return;
    }
    auto it = m_cache.find(path);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool sameVersion = it != m_cache.end() && it->modified == modified && it->size == size;
    if (sameVersion) {
        it->stamp = ++m_stamp;
        if (it->pending || !it->mime.isEmpty() || now < it->retryAfter) {
            return; // being read, read already, or a failed read still in its negative-cache lifetime
        }
        // the negative-cache lifetime expired: fall through and read this version again
    }
    auto token = std::make_shared<std::atomic_bool>(false);
    if (it != m_cache.end()) {
        if (it->token) {
            *it->token = true;
        }
        if (!it->pending) {
            --m_doneCount;
        }
        if (!sameVersion) {
            it->failures = 0; // a new version starts with a fresh retry budget; a retry of this one keeps its count
        }
        it->modified = modified;
        it->size = size;
        it->pending = true;
        it->mime.clear();
        it->retryAfter = 0;
        it->stamp = ++m_stamp;
        it->token = token;
    } else {
        Entry entry;
        entry.modified = modified;
        entry.size = size;
        entry.pending = true;
        entry.stamp = ++m_stamp;
        entry.token = token;
        m_cache.insert(path, entry);
        ++m_cacheSize;
    }
    evict();
    m_queue.append({path, modified, size, token});
    // Bound the pending queue: the newest requests are read first (LIFO), the oldest are dropped and asked again if
    // they come back into view.
    while (m_queue.size() > 4096) {
        const Queued queued = m_queue.takeFirst();
        auto queuedIt = m_cache.find(queued.path);
        if (queuedIt == m_cache.end() || !queuedIt->pending || queuedIt->token != queued.token) {
            continue;
        }
        if (queuedIt->token) {
            *queuedIt->token = true;
        }
        m_cache.erase(queuedIt);
        --m_cacheSize;
        scheduleRetry(queued.path, NgContentRetryDelayMs + int(qHash(queued.path) % 5000)); // spread the herd
        
    }
    schedule();
}

void NgContentType::store(const QString &path, qint64 modified, qint64 size, const QString &mime, const std::shared_ptr<std::atomic_bool> &token)
{
    auto it = m_cache.find(path);
    if (it == m_cache.end() || it->modified != modified || it->size != size || it->token != token || !it->pending) {
        return; // changed meanwhile: a newer read is on its way
    }
    evict(); // (while this entry is still pending: it is not the one evicted just as it arrives)
    it = m_cache.find(path);
    if (it == m_cache.end() || it->token != token || !it->pending) {
        return;
    }
    it->pending = false;
    it->mime = mime;
    it->token.reset();
    ++m_doneCount;
    if (mime.isEmpty()) {
        // A failed/unreadable/version-mismatched read is a bounded negative cache entry: exponential backoff with
        // jitter, and a bounded number of automatic retries (a refresh/forget or an explicit request starts over).
        ++it->failures;
        Q_EMIT found(path);
        if (it->failures <= NgContentMaxAutoRetries) {
            const int delay = ngContentRetryDelayMs(path, it->failures);
            it->retryAfter = QDateTime::currentMSecsSinceEpoch() + delay;
            scheduleRetry(path, delay);
        } else {
            it->retryAfter = 0; // no automatic retry; an explicit request/refresh may still try again
        }
        return;
    }
    it->retryAfter = 0;
    it->failures = 0;
    Q_EMIT found(path);
}

void NgContentType::scheduleRetry(const QString &path, int delayMs)
{
    QTimer::singleShot(delayMs, this, [this, path] {
        auto it = m_cache.find(path);
        if (it != m_cache.end() && (it->pending || !it->mime.isEmpty())) {
            return; // already being read again or succeeded meanwhile
        }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (it != m_cache.end() && it->retryAfter > now) {
            scheduleRetry(path, int(it->retryAfter - now));
            return;
        }
        Q_EMIT retry(path);
    });
}

void NgContentType::forget(const QString &path)
{
    auto it = m_cache.find(path);
    if (it == m_cache.end()) {
        return;
    }
    if (it->token) {
        *it->token = true; // a read in flight checks it before reading and drops its answer
    }
    if (!it->pending) {
        --m_doneCount;
    }
    m_cache.erase(it);
    --m_cacheSize;
    // an interested view (another model, or this one after a refresh) may ask again; queued so it does not run
    // inside the refresh/forget caller
    Q_EMIT retry(path);
}

#include "moc_ngfacts.cpp"
