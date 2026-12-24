// SPDX-License-Identifier: GPL-3.0-or-later
#include "search.h"

static bool ofWord(QChar c)
{
    return c.isLetterOrNumber() || c.isMark() || c == u'_' || c.isSurrogate();
}

Search::Search(const QString &what, bool cased, bool words, bool expression)
    : m_what(what)
    , m_cased(cased)
    , m_words(words)
    , m_expression(expression)
{
    if (expression) {
        m_re = QRegularExpression(what, QRegularExpression::UseUnicodePropertiesOption | (cased ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption));
        m_re.optimize();
    }
}

bool Search::in(QStringView line, qint64 at, const Found &found) const
{
    const auto alone = [&](qsizetype i, qsizetype n) { return !m_words || ((i == 0 || !ofWord(line[i - 1])) && (i + n == line.size() || !ofWord(line[i + n]))); };
    if (m_expression) {
        QString clean; // the engine takes only valid letters
        if (!line.isValidUtf16()) {
            clean = line.toString();
            for (qsizetype i = 0; i < clean.size(); ++i) {
                if (clean[i].isHighSurrogate() && i + 1 < clean.size() && clean[i + 1].isLowSurrogate())
                    ++i;
                else if (clean[i].isSurrogate())
                    clean[i] = QChar::ReplacementCharacter;
            }
            line = clean;
        }
        for (QRegularExpressionMatchIterator it = m_re.globalMatchView(line); it.hasNext();) {
            const QRegularExpressionMatch match = it.next();
            if (match.capturedLength() > 0 && alone(match.capturedStart(), match.capturedLength()) && !found(at + match.capturedStart(), match.capturedLength(), &match))
                return false;
        }
        return true;
    }
    const QStringMatcher matcher(m_what, m_cased ? Qt::CaseSensitive : Qt::CaseInsensitive);
    for (qsizetype i = 0; (i = matcher.indexIn(line, i)) >= 0;) {
        if (!alone(i, m_what.size())) {
            ++i;
            continue;
        }
        if (!found(at + i, m_what.size(), nullptr))
            return false;
        i += m_what.size();
    }
    return true;
}

bool Search::in(const Text &text, qint64 pos, const std::atomic_bool *stop, const Found &found) const
{
    if (!valid())
        return true;
    qsizetype piece = text.pieceOf(pos);
    for (qint64 lines = 0; pos < text.size(); ++lines) {
        if (stop && !(lines & 1023) && stop->load(std::memory_order_relaxed))
            return false;
        qint64 end, next;
        text.scan(pos, &end, &next);
        while (piece + 1 < text.pieces() && text.startOf(piece + 1) <= pos)
            ++piece;
        if (end > pos) {
            const QStringView s = text.piece(piece);
            const qint64 from = pos - text.startOf(piece);
            if (end - text.startOf(piece) <= s.size() ? !in(s.sliced(from, end - pos), pos, found) : !in(text.mid(pos, end - pos), pos, found))
                return false;
        }
        pos = next;
    }
    return true;
}

QString Search::fill(const QRegularExpressionMatch &match, const QString &with, const QString &ending) const
{
    QString s;
    for (qsizetype i = 0; i < with.size(); ++i) {
        if (with[i] != u'\\' || i + 1 == with.size()) {
            s += with[i];
            continue;
        }
        const QChar c = with[++i];
        if (c >= u'0' && c <= u'9')
            s += match.captured(c.unicode() - u'0');
        else if (c == u'n')
            s += ending;
        else if (c == u't')
            s += u'\t';
        else
            s += c;
    }
    return s;
}

QString Search::replacement(const Text &text, qint64 at, qint64 size, const QString &with, const QString &ending) const
{
    if (!m_expression)
        return with;
    // the whole line, so that what the expression says of the neighbours holds
    const qint64 line = text.lineOf(at), start = text.lineStart(line);
    const QString s = text.mid(start, text.lineEnd(line) - start);
    const QRegularExpressionMatch match = m_re.match(s, at - start, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
    return match.hasMatch() && match.capturedLength() == size ? fill(match, with, ending) : text.mid(at, size);
}

Text Search::replaceAll(const Text &text, const QString &with, const QString &ending, const std::atomic_bool *stop, qint64 *count) const
{
    Text out;
    QString part;
    qint64 done = 0; // of the old text
    *count = 0;
    const auto keep = [&](qint64 to) { // what is between two matches
        while (done < to) {
            const qint64 now = qMin<qint64>(to - done, 1 << 20);
            part += text.mid(done, now);
            done += now;
            if (part.size() > 1 << 20) {
                out.append(part);
                part.clear();
            }
        }
    };
    const bool whole = in(text, 0, stop, [&](qint64 at, qint64 size, const QRegularExpressionMatch *match) {
        keep(at);
        part += match ? fill(*match, with, ending) : with;
        done += size;
        ++*count;
        return true;
    });
    if (!whole)
        return text;
    keep(text.size());
    out.append(part);
    return out;
}
