/*
 * SPDX-FileCopyrightText: 2011 Janardhan Reddy <annapareddyjanardhanreddy@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kfileitemmodelfilter.h"

#include "kitemviews/kitemlistwidget.h" // dolphin-ng: ngKindFor

#include <QRegularExpression>

#include <algorithm>

#include <KFileItem>

KFileItemModelFilter::KFileItemModelFilter()
    : m_filterMode(Glob)
    , m_caseSensitive(false)
    , m_regExp(nullptr)
    , m_lowerCasePattern()
    , m_pattern()
{
}

KFileItemModelFilter::~KFileItemModelFilter()
{
    delete m_regExp;
    m_regExp = nullptr;
}

void KFileItemModelFilter::setPattern(const QString &filter)
{
    m_pattern = filter;
    m_lowerCasePattern = filter.toLower();

    updateFilter();
}

void KFileItemModelFilter::setFilterMode(FilterMode mode)
{
    m_filterMode = mode;
    updateFilter();
}

KFileItemModelFilter::FilterMode KFileItemModelFilter::filterMode() const
{
    return m_filterMode;
}

void KFileItemModelFilter::setCaseSensitive(bool caseSensitive)
{
    m_caseSensitive = caseSensitive;
    updateFilter();
}

bool KFileItemModelFilter::isCaseSensitive() const
{
    return m_caseSensitive;
}

QString KFileItemModelFilter::pattern() const
{
    return m_pattern;
}

void KFileItemModelFilter::updateFilter()
{
    if (m_filterMode == PlainText) {
        return;
    }

    if (!m_regExp) {
        m_regExp = new QRegularExpression();
    }

    QRegularExpression::PatternOptions options = m_caseSensitive ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption;
    if (m_filterMode == Regex) {
        m_regExp->setPattern(m_pattern);
        m_regExp->setPatternOptions(options);
    } else if (m_filterMode == Glob) {
        m_regExp->setPattern(QRegularExpression::wildcardToRegularExpression(m_pattern, QRegularExpression::UnanchoredWildcardConversion));
        m_regExp->setPatternOptions(options);
    }
}

void KFileItemModelFilter::setMimeTypes(const QStringList &types)
{
    m_mimeTypes = types;
}

QStringList KFileItemModelFilter::mimeTypes() const
{
    return m_mimeTypes;
}

void KFileItemModelFilter::setExcludeMimeTypes(const QStringList &types)
{
    m_excludeMimeTypes = types;
}

QStringList KFileItemModelFilter::excludeMimeTypes() const
{
    return m_excludeMimeTypes;
}

// dolphin-ng: the kinds, up to ngLooksAtType()
void KFileItemModelFilter::setNgKinds(int kinds)
{
    m_ngKinds = kinds;
}

int KFileItemModelFilter::ngKinds() const
{
    return m_ngKinds;
}

bool KFileItemModelFilter::ngLooksAtType() const
{
    return !m_mimeTypes.isEmpty() || !m_excludeMimeTypes.isEmpty() || m_ngKinds;
}

bool KFileItemModelFilter::hasSetFilters() const
{
    return !m_pattern.isEmpty() || ngLooksAtType(); // dolphin-ng: the kinds too
}

bool KFileItemModelFilter::matches(const KFileItem &item, const QString &displayMime) const
{
    const bool hasPatternFilter = !m_pattern.isEmpty();
    const bool hasMimeTypesFilter = ngLooksAtType(); // dolphin-ng: the kinds too

    // If no filter is set, return true.
    if (!hasPatternFilter && !hasMimeTypesFilter) {
        return true;
    }

    // If both filters are set, return true when both filters are matched
    if (hasPatternFilter && hasMimeTypesFilter) {
        return (matchesPattern(item) && matchesType(item, displayMime));
    }

    // If only one filter is set, return true when that filter is matched
    if (hasPatternFilter) {
        return matchesPattern(item);
    }

    return matchesType(item, displayMime);
}

bool KFileItemModelFilter::matchesPattern(const KFileItem &item) const
{
    if (m_filterMode == Glob || m_filterMode == Regex) {
        return m_regExp->isValid() && m_regExp->match(item.text()).hasMatch();
    } else if (m_caseSensitive) {
        return item.text().contains(m_pattern);
    } else {
        return item.text().toLower().contains(m_lowerCasePattern);
    }
}

bool KFileItemModelFilter::matchesType(const KFileItem &item, const QString &displayMime) const
{
    // dolphin-ng: the temporary-file filter is the one exclusion that looks at the item's own type and must not
    // resolve an unknown MIME while a directory is loaded; check it first, without asking for the type
    static const QString temporaryMime = QStringLiteral("application/x-trash");
    if (m_excludeMimeTypes.contains(temporaryMime) && item.currentMimeType().name() == temporaryMime) {
        return false;
    }

    // the effective type is resolved lazily: only a remaining exclusion or an inclusion list needs it
    QString effectiveMime;
    bool resolved = false;
    const auto effective = [&]() -> const QString & {
        if (!resolved) {
            effectiveMime = displayMime.isEmpty() ? item.mimetype() : displayMime;
            resolved = true;
        }
        return effectiveMime;
    };

    for (const QString &excludeMimetype : m_excludeMimeTypes) {
        if (excludeMimetype != temporaryMime && effective() == excludeMimetype) {
            return false;
        }
    }

    // dolphin-ng: the kinds, told as the item's badge tells them
    if (m_ngKinds && !(m_ngKinds & (1 << int(ngKindFor(item.text(), item.isDir(), item.isDir() ? QString() : effective()).category)))) {
        return false;
    }

    if (m_mimeTypes.isEmpty()) {
        return true;
    }
    return m_mimeTypes.contains(effective());
}
