/*
 * SPDX-FileCopyrightText: 2026 Dolphin NG contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kitemviews/kitemlistwidget.h"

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
    void extensionOnly();
    void mimeWins();
    void octetStreamFallsBack();
    void directories();
    void specialColours();
    void mimeFamilies();
};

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

    // The extension keeps giving the label where it is honest, even when the type gives the category.
    const NgKind log = ngKindFor(QStringLiteral("build.log"), false, QStringLiteral("text/plain"));
    QCOMPARE(log.category, NgKind::Document);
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
}

QTEST_GUILESS_MAIN(NgKindTest)

#include "ngkindtest.moc"