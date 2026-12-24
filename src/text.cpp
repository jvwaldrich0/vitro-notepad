// SPDX-License-Identifier: GPL-3.0-or-later
#include "text.h"

#include <algorithm>

static constexpr qsizetype Usual = 32 * 1024, Most = 64 * 1024, Few = 4 * 1024;

int Text::breaksOf(QStringView s)
{
    const char16_t *p = s.utf16();
    const qsizetype n = s.size();
    int feeds = 0, returns = 0;
    for (qsizetype i = 0; i < n; ++i) {
        feeds += p[i] == u'\n';
        returns += p[i] == u'\r';
    }
    if (returns) {
        for (qsizetype i = 0; i + 1 < n; ++i)
            returns -= p[i] == u'\r' && p[i + 1] == u'\n';
    }
    return feeds + returns;
}

bool Text::splits(QStringView a, QStringView b)
{
    if (a.isEmpty() || b.isEmpty())
        return false;
    return (a.back() == u'\r' && b.front() == u'\n') || (a.back().isHighSurrogate() && b.front().isLowSurrogate());
}

QList<Text::Piece> Text::cut(QStringView s)
{
    QList<Piece> pieces;
    pieces.reserve(s.size() / Usual + 1);
    while (!s.isEmpty()) {
        qsizetype n = s.size() <= Most ? s.size() : Usual;
        if (n < s.size() && splits(s.first(n), s.sliced(n)))
            --n;
        Piece piece;
        piece.s = s.first(n).toString();
        piece.breaks = breaksOf(piece.s);
        pieces.append(std::move(piece));
        s = s.sliced(n);
    }
    return pieces;
}

void Text::count(qsizetype from)
{
    qint64 at = 0, line = 0;
    if (from > 0) {
        const Piece &before = m_pieces.at(from - 1);
        at = before.at + before.s.size();
        line = before.line + before.breaks;
    }
    for (qsizetype i = from; i < m_pieces.size(); ++i) {
        Piece &piece = m_pieces[i];
        piece.at = at;
        piece.line = line;
        at += piece.s.size();
        line += piece.breaks;
    }
    m_size = at;
    m_breaks = line;
}

void Text::mend(qsizetype i)
{
    if (i <= 0 || i >= m_pieces.size())
        return;
    const QString &a = m_pieces.at(i - 1).s, &b = m_pieces.at(i).s;
    if (!splits(a, b) && !(qMin(a.size(), b.size()) < Few && a.size() + b.size() <= Usual))
        return;
    const QList<Piece> joined = cut(QString(a + b));
    m_pieces.remove(i - 1, 2);
    for (qsizetype k = 0; k < joined.size(); ++k)
        m_pieces.insert(i - 1 + k, joined[k]);
}

void Text::append(QStringView s)
{
    if (s.isEmpty())
        return;
    const qsizetype was = m_pieces.size();
    m_pieces.append(cut(s));
    mend(was);
    count(qMax<qsizetype>(0, was - 1));
}

qsizetype Text::pieceOf(qint64 pos) const
{
    const auto it = std::upper_bound(m_pieces.begin(), m_pieces.end(), pos, [](qint64 pos, const Piece &piece) { return pos < piece.at; });
    return qMax<qsizetype>(0, it - m_pieces.begin() - 1);
}

void Text::replace(qint64 pos, qint64 size, QStringView with)
{
    pos = qBound<qint64>(0, pos, m_size);
    size = qBound<qint64>(0, size, m_size - pos);
    if (!size && with.isEmpty())
        return;
    if (m_pieces.isEmpty())
        return append(with);
    const qsizetype first = pieceOf(pos), last = pieceOf(pos + size);
    const Piece &a = m_pieces.at(first), &b = m_pieces.at(last);
    if (first == last && a.s.size() - size + with.size() <= Most && a.s.size() - size + with.size() > 0) { // typing: one piece, in place
        Piece &piece = m_pieces[first];
        piece.s.replace(pos - piece.at, size, with.data(), with.size());
        piece.breaks = breaksOf(piece.s);
    } else {
        const QString joined = a.s.first(pos - a.at) + with + b.s.sliced(pos + size - b.at);
        const QList<Piece> made = cut(joined);
        QList<Piece> all;
        all.reserve(m_pieces.size() - (last - first + 1) + made.size());
        all.append(m_pieces.first(first));
        all.append(made);
        all.append(m_pieces.sliced(last + 1));
        m_pieces = std::move(all);
        mend(first + made.size());
    }
    if (first + 1 < m_pieces.size())
        mend(first + 1);
    mend(first);
    count(qMax<qsizetype>(0, first - 1));
}

QChar Text::at(qint64 pos) const
{
    if (pos < 0 || pos >= m_size)
        return {};
    const Piece &piece = m_pieces.at(pieceOf(pos));
    return piece.s.at(pos - piece.at);
}

QString Text::mid(qint64 pos, qint64 size) const
{
    pos = qBound<qint64>(0, pos, m_size);
    size = size < 0 ? m_size - pos : qMin(size, m_size - pos);
    QString s;
    if (!size)
        return s;
    s.reserve(size);
    for (qsizetype i = pieceOf(pos); size > 0; ++i) {
        const Piece &piece = m_pieces.at(i);
        const QStringView part = QStringView(piece.s).sliced(pos - piece.at).first(qMin<qint64>(size, piece.at + piece.s.size() - pos));
        s += part;
        pos += part.size();
        size -= part.size();
    }
    return s;
}

qint64 Text::lineOf(qint64 pos) const
{
    if (pos <= 0 || m_pieces.isEmpty())
        return 0;
    if (pos >= m_size)
        return m_breaks;
    const Piece &piece = m_pieces.at(pieceOf(pos));
    const QStringView before = QStringView(piece.s).first(pos - piece.at);
    int breaks = breaksOf(before);
    if (splits(before, QStringView(piece.s).sliced(before.size())) && before.back() == u'\r')
        --breaks; // in the middle of CR LF is still on the line
    return piece.line + breaks;
}

qint64 Text::lineStart(qint64 line) const
{
    if (line <= 0)
        return 0;
    if (line > m_breaks)
        return m_size;
    // the last piece with fewer breaks before it than wanted holds the break
    auto it = std::lower_bound(m_pieces.begin(), m_pieces.end(), line, [](const Piece &piece, qint64 line) { return piece.line < line; });
    const Piece &piece = *(it - 1);
    qint64 left = line - piece.line;
    const char16_t *p = QStringView(piece.s).utf16();
    for (qsizetype i = 0, n = piece.s.size(); i < n; ++i) {
        if (p[i] == u'\n' || (p[i] == u'\r' && !(i + 1 < n && p[i + 1] == u'\n'))) {
            if (!--left)
                return piece.at + i + 1;
        }
    }
    return m_size;
}

qint64 Text::lineEnd(qint64 line) const
{
    if (line >= m_breaks)
        return m_size;
    const qint64 next = lineStart(line + 1);
    return next >= 2 && at(next - 1) == u'\n' && at(next - 2) == u'\r' ? next - 2 : next - 1;
}

void Text::scan(qint64 pos, qint64 *end, qint64 *next) const
{
    *end = *next = m_size;
    if (pos >= m_size)
        return;
    for (qsizetype i = pieceOf(pos); i < m_pieces.size(); ++i) {
        const Piece &piece = m_pieces.at(i);
        const char16_t *p = QStringView(piece.s).utf16();
        const qsizetype n = piece.s.size();
        for (qsizetype k = qMax<qint64>(0, pos - piece.at); k < n; ++k) {
            if (p[k] == u'\n' || p[k] == u'\r') {
                *end = piece.at + k;
                *next = *end + (p[k] == u'\r' && k + 1 < n && p[k + 1] == u'\n' ? 2 : 1);
                return;
            }
        }
    }
}

bool Text::operator==(const Text &other) const
{
    if (m_size != other.m_size || m_breaks != other.m_breaks)
        return false;
    qsizetype i = 0, k = 0, x = 0, y = 0;
    while (i < m_pieces.size()) {
        const QStringView a = piece(i).sliced(x), b = other.piece(k).sliced(y);
        const qsizetype n = qMin(a.size(), b.size());
        if (a.first(n) != b.first(n))
            return false;
        x = n == a.size() ? (++i, 0) : x + n;
        y = n == b.size() ? (++k, 0) : y + n;
    }
    return true;
}

bool Text::sound() const
{
    qint64 at = 0, line = 0;
    for (qsizetype i = 0; i < m_pieces.size(); ++i) {
        const Piece &piece = m_pieces.at(i);
        if (piece.s.isEmpty() || piece.s.size() > Most + 1 || piece.at != at || piece.line != line || piece.breaks != breaksOf(piece.s))
            return false;
        if (i && splits(m_pieces.at(i - 1).s, piece.s))
            return false;
        at += piece.s.size();
        line += piece.breaks;
    }
    return at == m_size && line == m_breaks;
}
