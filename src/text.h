// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QString>

// A long text in small pieces, with the line endings as they are in the file. An edit touches one piece.
// A copy shares the pieces, so another thread can save or search one while this one is typed in.
class Text
{
public:
    Text() = default;
    explicit Text(const QString &s) { append(s); }

    qint64 size() const { return m_size; }
    qint64 lines() const { return m_breaks + 1; }
    QChar at(qint64 pos) const; // a null one outside
    QString mid(qint64 pos, qint64 size = -1) const;
    QString all() const { return mid(0); }

    void append(QStringView s);
    void replace(qint64 pos, qint64 size, QStringView with);

    qint64 lineOf(qint64 pos) const;
    qint64 lineStart(qint64 line) const;
    qint64 lineEnd(qint64 line) const; // before what ends it
    // the line that starts at pos: where it ends, and where the next one starts (the same at the end of the text)
    void scan(qint64 pos, qint64 *end, qint64 *next) const;

    qsizetype pieces() const { return m_pieces.size(); }
    QStringView piece(qsizetype i) const { return m_pieces[i].s; }
    qsizetype pieceOf(qint64 pos) const; // the last one for the end
    qint64 startOf(qsizetype piece) const { return m_pieces[piece].at; }

    bool operator==(const Text &other) const;
    bool sound() const; // for the tests

private:
    struct Piece {
        QString s;
        qint64 at = 0, line = 0; // what is before it
        int breaks = 0;
    };
    static int breaksOf(QStringView s);
    static bool splits(QStringView a, QStringView b); // a line ending or a pair would be cut in two
    static QList<Piece> cut(QStringView s);
    void count(qsizetype from);
    void mend(qsizetype i); // the joint before i

    QList<Piece> m_pieces;
    qint64 m_size = 0, m_breaks = 0;
};
