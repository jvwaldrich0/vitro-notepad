// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "text.h"

#include <QRegularExpression>
#include <QStringMatcher>
#include <atomic>
#include <functional>

// What is looked for. It is found inside of lines, never across them.
class Search
{
public:
    Search() = default;
    Search(const QString &what, bool cased, bool words, bool expression);

    bool empty() const { return m_what.isEmpty(); }
    QString error() const { return m_expression ? (m_re.isValid() ? QString() : m_re.errorString()) : QString(); }
    bool valid() const { return !empty() && (!m_expression || m_re.isValid()); }
    bool operator==(const Search &) const = default;

    using Found = std::function<bool(qint64 at, qint64 size, const QRegularExpressionMatch *match)>; // false to stop
    bool in(QStringView line, qint64 at, const Found &found) const;
    // every line from the one that starts at pos; false if it was stopped
    bool in(const Text &text, qint64 pos, const std::atomic_bool *stop, const Found &found) const;

    // what stands for a match: in an expression \1 is its first group, \0 all of it, \n and \t what they are
    QString replacement(const Text &text, qint64 at, qint64 size, const QString &with, const QString &ending) const;
    Text replaceAll(const Text &text, const QString &with, const QString &ending, const std::atomic_bool *stop, qint64 *count) const;

private:
    QString fill(const QRegularExpressionMatch &match, const QString &with, const QString &ending) const;

    QString m_what;
    bool m_cased = false, m_words = false, m_expression = false;
    QRegularExpression m_re;
};
