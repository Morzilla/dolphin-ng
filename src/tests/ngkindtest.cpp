/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"

#include <KConfigGroup>
#include <KSharedConfig>
#include <QTemporaryDir>
#include <QTest>

/**
 * Dolphin NG classifies a file for its badge (the abbreviation, the colour, the category) from its name and,
 * when the caller has it, from its MIME type. The tests pin down the order: the MIME type decides the category
 * when it says something, the name gives the label, and everything falls back to the name alone when there is no
 * usable type (issue #7).
 */
class NgKindTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void extensionOnly();
    void mimeWins();
    void octetStreamFallsBack();
    void directories();
    void specialColours();
    void mimeFamilies();
    void contentTypeWins();
    void plainTextExtensions();
    void archiveQuickActionsFollowKdeType();
    void quickActionSettingsFollowEachKind();

private:
    QTemporaryDir m_configDir;
};

void NgKindTest::initTestCase()
{
    QVERIFY(m_configDir.isValid());
    qputenv("XDG_CONFIG_HOME", m_configDir.path().toUtf8());
}

void NgKindTest::extensionOnly()
{
    // Callers that pass no MIME type keep exactly what they had before.
    QCOMPARE(ngKindFor(QStringLiteral("photo.png"), false).category, NgKind::Image);
    QCOMPARE(ngKindFor(QStringLiteral("photo.png"), false).sigla, QStringLiteral("PNG"));

    QCOMPARE(ngKindFor(QStringLiteral("report.PDF"), false).category, NgKind::Document);
    QCOMPARE(ngKindFor(QStringLiteral("report.PDF"), false).sigla, QStringLiteral("PDF"));

    QCOMPARE(ngKindFor(QStringLiteral("book.tar.gz"), false).category, NgKind::Archive);
    QCOMPARE(ngKindFor(QStringLiteral("book.tar.gz"), false).sigla, QStringLiteral("TGZ"));

    QCOMPARE(ngKindFor(QStringLiteral("data.csv"), false).category, NgKind::Sheet);
    QCOMPARE(ngKindFor(QStringLiteral("tool.rpm"), false).category, NgKind::Package);

    // A name without a usable extension stays Other, with the old label.
    QCOMPARE(ngKindFor(QStringLiteral("README"), false).category, NgKind::Other);
    QCOMPARE(ngKindFor(QStringLiteral("README"), false).sigla, QStringLiteral("FILE"));
    QCOMPARE(ngKindFor(QStringLiteral("archive.verylong"), false).category, NgKind::Other);
    QCOMPARE(ngKindFor(QStringLiteral("archive.verylong"), false).sigla, QStringLiteral("FILE"));
}

void NgKindTest::mimeWins()
{
    // No extension at all: the type has to name both the category and a readable label.
    const NgKind text = ngKindFor(QStringLiteral("notes"), false, QStringLiteral("text/plain"));
    QCOMPARE(text.category, NgKind::Document);
    QCOMPARE(text.sigla, QStringLiteral("TXT"));

    const NgKind picture = ngKindFor(QStringLiteral("screenshot"), false, QStringLiteral("image/png"));
    QCOMPARE(picture.category, NgKind::Image);
    QCOMPARE(picture.sigla, QStringLiteral("PNG"));

    // The extension keeps giving the category and label where the type is only text/plain.
    const NgKind log = ngKindFor(QStringLiteral("build.log"), false, QStringLiteral("text/plain"));
    QCOMPARE(log.category, NgKind::Data);
    QCOMPARE(log.sigla, QStringLiteral("LOG"));

    // A name that lies is overruled by the type, label included: the badge tells what the file holds.
    const NgKind renamed = ngKindFor(QStringLiteral("paper.txt"), false, QStringLiteral("application/pdf"));
    QCOMPARE(renamed.category, NgKind::Document);
    QCOMPARE(renamed.sigla, QStringLiteral("PDF"));
    QCOMPARE(renamed.tint, QColor(238, 108, 98));

    const NgKind spreadsheet = ngKindFor(QStringLiteral("fake.png"), false, QStringLiteral("application/vnd.ms-excel"));
    QCOMPARE(spreadsheet.category, NgKind::Sheet);
    QCOMPARE(spreadsheet.sigla, QStringLiteral("XLS"));

    const NgKind binary = ngKindFor(QStringLiteral("program.pdf"), false, QStringLiteral("application/x-executable"));
    QCOMPARE(binary.category, NgKind::Package);
    QCOMPARE(binary.sigla, QStringLiteral("ELF"));

    // (a source file named .rb keeps its own label: its type is only "some text")
    const NgKind source = ngKindFor(QStringLiteral("script.rb"), false, QStringLiteral("text/x-ruby"));
    QCOMPARE(source.category, NgKind::Data);
    QCOMPARE(source.sigla, QStringLiteral("RB"));

    // (a document that holds only text is not the document its name says)
    const NgKind textInDocx = ngKindFor(QStringLiteral("CV.docx"), false, QStringLiteral("text/plain"));
    QCOMPARE(textInDocx.category, NgKind::Document);
    QCOMPARE(textInDocx.sigla, QStringLiteral("TXT"));

    // (a picture named .jpg is a JPG by its name; if it is a PNG inside, the badge says PNG)
    const NgKind pngInJpg = ngKindFor(QStringLiteral("photo.jpg"), false, QStringLiteral("image/png"));
    QCOMPARE(pngInJpg.category, NgKind::Image);
    QCOMPARE(pngInJpg.sigla, QStringLiteral("PNG"));

    // (an extension that only spells its family otherwise stays: .jpeg is a JPG, .opus is an OGG)
    QCOMPARE(ngKindFor(QStringLiteral("photo.jpeg"), false, QStringLiteral("image/jpeg")).sigla, QStringLiteral("JPEG"));
    QCOMPARE(ngKindFor(QStringLiteral("track.opus"), false, QStringLiteral("audio/ogg")).sigla, QStringLiteral("OPUS"));

    // (an archive named .tar.gz keeps TGZ only while it is tar compressed that way)
    const NgKind zipInTarball = ngKindFor(QStringLiteral("source.tar.gz"), false, QStringLiteral("application/zip"));
    QCOMPARE(zipInTarball.category, NgKind::Archive);
    QCOMPARE(zipInTarball.sigla, QStringLiteral("ZIP"));

    // (an archive named .tar.gz keeps the label its name gives)
    const NgKind tarball = ngKindFor(QStringLiteral("source.tar.gz"), false, QStringLiteral("application/gzip"));
    QCOMPARE(tarball.sigla, QStringLiteral("TGZ"));
    QCOMPARE(tarball.category, NgKind::Archive);

    const NgKind image = ngKindFor(QStringLiteral("raw.cr2"), false, QStringLiteral("image/x-canon-cr2"));
    QCOMPARE(image.category, NgKind::Image);
    QCOMPARE(image.sigla, QStringLiteral("CR2"));

    // An unknown application type says nothing: the name is still asked.
    QCOMPARE(ngKindFor(QStringLiteral("song.mp3"), false, QStringLiteral("application/x-unknown")).category, NgKind::Media);
}

void NgKindTest::octetStreamFallsBack()
{
    // "application/octet-stream" says only that nothing better was known.
    const NgKind media = ngKindFor(QStringLiteral("movie.mkv"), false, QStringLiteral("application/octet-stream"));
    QCOMPARE(media.category, NgKind::Media);
    QCOMPARE(media.sigla, QStringLiteral("MKV"));

    const NgKind archive = ngKindFor(QStringLiteral("source.tar.xz"), false, QStringLiteral("application/octet-stream"));
    QCOMPARE(archive.category, NgKind::Archive);
    QCOMPARE(archive.sigla, QStringLiteral("TXZ"));

    const NgKind other = ngKindFor(QStringLiteral("mystery"), false, QStringLiteral("application/octet-stream"));
    QCOMPARE(other.category, NgKind::Other);
    QCOMPARE(other.sigla, QStringLiteral("FILE"));
}

void NgKindTest::directories()
{
    QCOMPARE(ngKindFor(QStringLiteral("photos"), true).category, NgKind::Folder);
    QCOMPARE(ngKindFor(QStringLiteral("photos"), true).sigla, QStringLiteral("DIR"));
    QCOMPARE(ngKindFor(QStringLiteral("photos"), true, QStringLiteral("inode/directory")).category, NgKind::Folder);
    // (a name that looks like a file is a folder when it is one)
    QCOMPARE(ngKindFor(QStringLiteral("folder.png"), true, QStringLiteral("application/pdf")).category, NgKind::Folder);
}

void NgKindTest::specialColours()
{
    // Types everyone knows by colour keep it when the type, not the name, gave the label.
    const NgKind pdf = ngKindFor(QStringLiteral("document"), false, QStringLiteral("application/pdf"));
    QCOMPARE(pdf.sigla, QStringLiteral("PDF"));
    QCOMPARE(pdf.tint, QColor(238, 108, 98));

    const NgKind slides = ngKindFor(QStringLiteral("talk"), false, QStringLiteral("application/vnd.ms-powerpoint"));
    QCOMPARE(slides.sigla, QStringLiteral("PPT"));
    QCOMPARE(slides.tint, QColor(238, 150, 104));

    const NgKind rpm = ngKindFor(QStringLiteral("package"), false, QStringLiteral("application/x-rpm"));
    QCOMPARE(rpm.sigla, QStringLiteral("RPM"));
    QCOMPARE(rpm.tint, QColor(214, 72, 104));
}

void NgKindTest::mimeFamilies()
{
    QCOMPARE(ngKindFor(QStringLiteral("clip"), false, QStringLiteral("video/mp4")).category, NgKind::Media);
    QCOMPARE(ngKindFor(QStringLiteral("song"), false, QStringLiteral("audio/flac")).category, NgKind::Media);
    QCOMPARE(ngKindFor(QStringLiteral("page"), false, QStringLiteral("text/html")).category, NgKind::Data);
    QCOMPARE(ngKindFor(QStringLiteral("table"), false, QStringLiteral("text/csv")).category, NgKind::Sheet);
    QCOMPARE(ngKindFor(QStringLiteral("sheet"), false, QStringLiteral("application/vnd.oasis.opendocument.spreadsheet")).category, NgKind::Sheet);
    QCOMPARE(ngKindFor(QStringLiteral("notes"), false, QStringLiteral("application/vnd.oasis.opendocument.text")).category, NgKind::Document);
    QCOMPARE(ngKindFor(QStringLiteral("dataset"), false, QStringLiteral("application/x-tar")).category, NgKind::Archive);
    QCOMPARE(ngKindFor(QStringLiteral("installer"), false, QStringLiteral("application/vnd.debian.binary-package")).category, NgKind::Package);
    // a text/x-* type without a label of its own is not cut into a meaningless abbreviation (MAKEF)
    QCOMPARE(ngKindFor(QStringLiteral("Makefile"), false, QStringLiteral("text/x-makefile")).sigla, QStringLiteral("MAKE"));
    QCOMPARE(ngKindFor(QStringLiteral("notes"), false, QStringLiteral("text/x-some-unknown-format")).sigla, QStringLiteral("FILE"));
}

void NgKindTest::contentTypeWins()
{
    // a type that says what the name says, or nothing at all, changes nothing
    QVERIFY(!ngContentTypeWins(QStringLiteral("image/png"), QStringLiteral("image/png")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("image/png"), QStringLiteral("application/octet-stream")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("image/png"), QString()));

    // the name told nothing: the contents say more
    QVERIFY(ngContentTypeWins(QStringLiteral("application/octet-stream"), QStringLiteral("image/png")));
    QVERIFY(ngContentTypeWins(QString(), QStringLiteral("application/pdf")));

    // families that differ: the file was renamed (each of the corpus' lies)
    QVERIFY(ngContentTypeWins(QStringLiteral("text/plain"), QStringLiteral("application/pdf")));
    QVERIFY(ngContentTypeWins(QStringLiteral("image/jpeg"), QStringLiteral("image/png")));
    QVERIFY(ngContentTypeWins(QStringLiteral("application/pdf"), QStringLiteral("application/x-executable")));
    QVERIFY(ngContentTypeWins(QStringLiteral("text/csv"), QStringLiteral("image/jpeg")));
    QVERIFY(ngContentTypeWins(QStringLiteral("application/vnd.ms-excel"), QStringLiteral("image/png")));

    // a type inside another keeps the name it was given (a .docx is a zip: the name says more)
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/vnd.openxmlformats-officedocument.wordprocessingml.document"), QStringLiteral("application/zip")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/vnd.oasis.opendocument.text"), QStringLiteral("application/zip")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/vnd.oasis.opendocument.spreadsheet"), QStringLiteral("application/zip")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/vnd.oasis.opendocument.presentation"), QStringLiteral("application/zip")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/epub+zip"), QStringLiteral("application/zip")));

    // a text type is only a guess of what a head scan sees: the name tells a README.md from an HTML page, a .js from a
    // .c — the maintainer found 891 of 60,000 honest files changing type without this
    QVERIFY(!ngContentTypeWins(QStringLiteral("text/markdown"), QStringLiteral("text/html")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("text/javascript"), QStringLiteral("text/x-csrc")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("text/css"), QStringLiteral("text/x-csrc")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("text/x-shellscript"), QStringLiteral("text/plain")));

    // types whose families match, or that Dolphin NG does not know by family, are left as the name says: a system
    // directory is full of true types that a content scan names more narrowly
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/x-sharedlib"), QStringLiteral("application/x-executable")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/x-msdownload"), QStringLiteral("application/vnd.microsoft.portable-executable")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("audio/ogg"), QStringLiteral("audio/x-vorbis+ogg")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/json"), QStringLiteral("application/schema+json")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/x-font-pcf"), QStringLiteral("application/gzip")));
    QVERIFY(!ngContentTypeWins(QStringLiteral("application/x-troff-man"), QStringLiteral("text/troff")));
}

void NgKindTest::plainTextExtensions()
{
    // text/plain is too weak to move a known data/sheet extension to Document
    for (const char *ext : {"conf", "ini", "log", "json", "xml", "yaml", "yml", "toml", "html", "css", "js", "mjs", "ts", "py", "rs", "c", "cpp", "h", "sh", "sql"}) {
        const QString suffix = QString::fromLatin1(ext);
        const NgKind kind = ngKindFor(QStringLiteral("file.") + suffix, false, QStringLiteral("text/plain"));
        QCOMPARE(kind.category, NgKind::Data);
        QCOMPARE(kind.sigla, suffix.toUpper());
    }
    for (const char *ext : {"csv", "tsv"}) {
        const QString suffix = QString::fromLatin1(ext);
        const NgKind kind = ngKindFor(QStringLiteral("file.") + suffix, false, QStringLiteral("text/plain"));
        QCOMPARE(kind.category, NgKind::Sheet);
        QCOMPARE(kind.sigla, suffix.toUpper());
    }

    // unknown text extensions keep their own label instead of becoming TXT; Document is fine
    for (const char *ext : {"adoc", "env", "lock", "cfg", "repo", "qrc", "zsh"}) {
        const QString suffix = QString::fromLatin1(ext);
        const NgKind kind = ngKindFor(QStringLiteral("file.") + suffix, false, QStringLiteral("text/plain"));
        QCOMPARE(kind.category, NgKind::Document);
        QCOMPARE(kind.sigla, suffix.toUpper());
    }

    // aliases of a known format keep the extension as the label too
    const NgKind yml = ngKindFor(QStringLiteral("config.yml"), false, QStringLiteral("application/yaml"));
    QCOMPARE(yml.category, NgKind::Data);
    QCOMPARE(yml.sigla, QStringLiteral("YML"));
    const NgKind tbz = ngKindFor(QStringLiteral("archive.tbz"), false, QStringLiteral("application/x-bzip1-compressed-tar"));
    QCOMPARE(tbz.category, NgKind::Archive);
    QCOMPARE(tbz.sigla, QStringLiteral("TBZ"));
    const NgKind mjs = ngKindFor(QStringLiteral("module.mjs"), false, QStringLiteral("text/javascript"));
    QCOMPARE(mjs.category, NgKind::Data);
    QCOMPARE(mjs.sigla, QStringLiteral("MJS"));
    QCOMPARE(ngKindFor(QStringLiteral("module.mjs"), false, QStringLiteral("application/javascript")).sigla, QStringLiteral("MJS"));
    QCOMPARE(ngKindFor(QStringLiteral("photo.jpeg"), false, QStringLiteral("image/jpeg")).sigla, QStringLiteral("JPEG"));
}

void NgKindTest::archiveQuickActionsFollowKdeType()
{
    auto offersExtraction = [](const QList<NgQuickAction> &actions) {
        for (const NgQuickAction &action : actions) {
            if (action.program == QLatin1String("ark") || action.program == QLatin1String("bsdtar")) {
                return true;
            }
        }
        return false;
    };

    // a display-only archive type does not offer extraction for a file KDE does not call an archive
    QVERIFY(!offersExtraction(ngQuickActionsFor(QStringLiteral("/tmp/ng-qa-display-zip.txt"),
                                                QStringLiteral("application/zip"), QStringLiteral("text/plain"))));

    // a non-archive display type does not take the extraction away from a KDE archive
    QVERIFY(offersExtraction(ngQuickActionsFor(QStringLiteral("/tmp/ng-qa-kde-zip.txt"),
                                               QStringLiteral("text/plain"), QStringLiteral("application/zip"))));
}

void NgKindTest::quickActionSettingsFollowEachKind()
{
    // a KDE archive whose display type is an image gets both extraction and image actions; the image settings
    // still govern the image actions (and the archive settings the extraction)
    KConfigGroup group = KSharedConfig::openConfig()->group(QStringLiteral("DolphinNG QuickActions"));
    group.writeEntry(QStringLiteral("Off_image"), QStringList{QStringLiteral("resize")});
    group.writeEntry(QStringLiteral("Off_archive"), QStringList{QStringLiteral("extract")});
    group.sync();

    const QList<NgQuickAction> actions = ngQuickActionsFor(QStringLiteral("/tmp/ng-qa-settings-archive.png"),
                                                           QStringLiteral("image/png"), QStringLiteral("application/zip"));
    bool hasExtract = false;
    bool hasResize = false;
    for (const NgQuickAction &action : actions) {
        hasExtract = hasExtract || action.id == QLatin1String("extract");
        hasResize = hasResize || action.id == QLatin1String("resize");
    }
    QVERIFY(!hasExtract);
    QVERIFY(!hasResize);

    group.deleteEntry(QStringLiteral("Off_image"));
    group.deleteEntry(QStringLiteral("Off_archive"));
    group.sync();
}

QTEST_GUILESS_MAIN(NgKindTest)

#include "ngkindtest.moc"