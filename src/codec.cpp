// SPDX-License-Identifier: GPL-3.0-or-later
#include "codec.h"

#include <QHash>
#include <QMutex>
#include <QStringDecoder>
#include <QStringEncoder>
#include <array>
#include <cstring>
#include <map>
#include <optional>

using namespace Qt::StringLiterals;

namespace
{
constexpr qsizetype Step = 1 << 20;

// The length of the letter that starts here, or 0 if these bytes aren't one (Unicode 15, table 3-7).
int letter(const uchar *p, qsizetype left)
{
    const uchar a = p[0];
    const auto next = [&](int i, uchar low = 0x80, uchar high = 0xBF) { return i < left && p[i] >= low && p[i] <= high; };
    if (a < 0x80)
        return 1;
    if (a >= 0xC2 && a <= 0xDF)
        return next(1) ? 2 : 0;
    if (a >= 0xE0 && a <= 0xEF)
        return next(1, a == 0xE0 ? 0xA0 : 0x80, a == 0xED ? 0x9F : 0xBF) && next(2) ? 3 : 0;
    if (a >= 0xF0 && a <= 0xF4)
        return next(1, a == 0xF0 ? 0x90 : 0x80, a == 0xF4 ? 0x8F : 0xBF) && next(2) && next(3) ? 4 : 0;
    return 0;
}

struct Facts {
    qint64 letters = 0, strange = 0, zeros = 0; // more than one byte, not UTF-8, 0
};

Facts look(QByteArrayView bytes)
{
    Facts facts;
    const uchar *p = reinterpret_cast<const uchar *>(bytes.data());
    const qsizetype n = bytes.size();
    for (qsizetype i = 0; i < n;) {
        if (quint64 eight; i + 8 <= n && (std::memcpy(&eight, p + i, 8), !(eight & 0x8080808080808080ull)) && !((eight - 0x0101010101010101ull) & ~eight & 0x8080808080808080ull)) {
            i += 8;
            continue;
        }
        const int size = letter(p + i, n - i);
        facts.zeros += !p[i];
        facts.letters += size > 1;
        facts.strange += !size;
        i += qMax(1, size);
    }
    return facts;
}

Text fromUtf8(QByteArrayView bytes)
{
    Text text;
    const uchar *p = reinterpret_cast<const uchar *>(bytes.data());
    const qsizetype n = bytes.size();
    QString s(qMin(n, Step) + 2, Qt::Uninitialized);
    for (qsizetype i = 0; i < n;) {
        char16_t *start = reinterpret_cast<char16_t *>(s.data()), *out = start, *const full = start + s.size() - 1;
        while (i < n && out < full) {
            if (quint64 eight; i + 8 <= n && out + 8 <= full && (std::memcpy(&eight, p + i, 8), !(eight & 0x8080808080808080ull))) {
                for (int k = 0; k < 8; ++k)
                    out[k] = p[i + k];
                i += 8;
                out += 8;
                continue;
            }
            const int size = letter(p + i, n - i);
            if (size == 1) {
                *out++ = p[i];
            } else if (size == 2) {
                *out++ = (p[i] & 0x1F) << 6 | (p[i + 1] & 0x3F);
            } else if (size == 3) {
                *out++ = (p[i] & 0x0F) << 12 | (p[i + 1] & 0x3F) << 6 | (p[i + 2] & 0x3F);
            } else if (size == 4) {
                const char32_t c = (p[i] & 0x07) << 18 | (p[i + 1] & 0x3F) << 12 | (p[i + 2] & 0x3F) << 6 | (p[i + 3] & 0x3F);
                *out++ = QChar::highSurrogate(c);
                *out++ = QChar::lowSurrogate(c);
            } else {
                *out++ = 0xDC00 + p[i];
            }
            i += qMax(1, size);
        }
        text.append(QStringView(start, out - start));
    }
    return text;
}

// An encoding of one byte for each letter, as a table in both directions.
struct Table {
    std::array<char16_t, 256> to;
    QHash<char16_t, uchar> from;
};

const Table *table(const QString &codec)
{
    static QMutex mutex;
    static std::map<QString, std::optional<Table>> known; // its tables never move
    const QMutexLocker lock(&mutex);
    if (const auto it = known.find(codec); it != known.end())
        return it->second ? &*it->second : nullptr;
    std::optional<Table> &made = known[codec];
    if (!QStringDecoder(codec.toLatin1().constData()).isValid())
        return nullptr;
    Table t;
    for (int b = 0; b < 256; ++b) {
        QStringDecoder decoder(codec.toLatin1().constData(), QStringDecoder::Flag::Stateless | QStringDecoder::Flag::ConvertInitialBom);
        const char byte = char(b);
        const QString s = decoder(QByteArrayView(&byte, 1));
        const bool good = !decoder.hasError() && s.size() == 1 && s[0] != QChar::ReplacementCharacter && !t.from.contains(s[0].unicode());
        if (b < 0x80 && (!good || s[0].unicode() != b))
            return nullptr; // not one byte for each, or not like ASCII
        t.to[b] = good ? s[0].unicode() : 0xDC00 + b;
        t.from.insert(t.to[b], b);
    }
    made = std::move(t);
    return &*made;
}

template<bool Big>
Text fromUtf16(QByteArrayView bytes)
{
    Text text;
    const uchar *p = reinterpret_cast<const uchar *>(bytes.data());
    const qsizetype n = bytes.size() / 2;
    QString s(qMin(n, Step), Qt::Uninitialized);
    for (qsizetype i = 0; i < n; i += s.size()) {
        const qsizetype now = qMin(n - i, s.size());
        char16_t *out = reinterpret_cast<char16_t *>(s.data());
        for (qsizetype k = 0; k < now; ++k)
            out[k] = Big ? p[2 * (i + k)] << 8 | p[2 * (i + k) + 1] : p[2 * (i + k) + 1] << 8 | p[2 * (i + k)];
        text.append(QStringView(out, now));
    }
    return text;
}

QByteArray bom(const Format &format)
{
    if (!format.bom)
        return {};
    if (format.codec == "UTF-8"_L1)
        return "\xEF\xBB\xBF"_ba;
    if (format.codec == "UTF-16LE"_L1)
        return "\xFF\xFE"_ba;
    if (format.codec == "UTF-16BE"_L1)
        return "\xFE\xFF"_ba;
    if (format.codec == "UTF-32LE"_L1)
        return QByteArray("\xFF\xFE\0\0", 4);
    if (format.codec == "UTF-32BE"_L1)
        return QByteArray("\0\0\xFE\xFF", 4);
    return {};
}

Format guess(QByteArrayView bytes, const Facts &facts)
{
    for (const auto &codec : {u"UTF-32LE"_s, u"UTF-32BE"_s, u"UTF-8"_s, u"UTF-16LE"_s, u"UTF-16BE"_s}) { // the longer mark first
        const Format format{codec, true};
        const int unit = codec.startsWith("UTF-32"_L1) ? 4 : codec.startsWith("UTF-16"_L1) ? 2 : 1;
        if (bytes.startsWith(bom(format)) && bytes.size() % unit == 0)
            return format;
    }
    if (facts.zeros && bytes.size() % 2 == 0) { // UTF-16 without its mark: letters of the West have a zero on one side
        qint64 even = 0, odd = 0;
        const qsizetype n = qMin<qsizetype>(bytes.size(), 65536);
        for (qsizetype i = 0; i < n; i += 2) {
            even += !bytes[i];
            odd += !bytes[i + 1];
        }
        if (odd * 5 > n && even * 50 <= n)
            return {u"UTF-16LE"_s, false};
        if (even * 5 > n && odd * 50 <= n)
            return {u"UTF-16BE"_s, false};
    }
    // text of another encoding hardly ever has bytes that make good UTF-8 by chance
    if (!facts.strange || facts.letters * 4 >= facts.strange || facts.zeros)
        return {};
    return {u"windows-1252"_s, false};
}

bool sameBytes(const Codec::Read &read, QByteArrayView bytes)
{
    qsizetype at = 0;
    const bool whole = Codec::encode(read.text, read.format, [&](QByteArrayView part) {
        const bool same = part.size() <= bytes.size() - at && !std::memcmp(part.data(), bytes.data() + at, part.size());
        at += part.size();
        return same;
    });
    return whole && at == bytes.size();
}
}

bool Codec::isUnicode(const QString &codec)
{
    return codec.startsWith("UTF-"_L1) || codec == "GB18030"_L1;
}

QStringList Codec::codecs()
{
    static const QStringList all = [] {
        QStringList list{u"UTF-8"_s, u"UTF-16LE"_s, u"UTF-16BE"_s};
        for (const auto &name : {u"windows-1252"_s, u"ISO-8859-1"_s, u"ISO-8859-15"_s, u"windows-1250"_s, u"ISO-8859-2"_s, u"windows-1251"_s, u"KOI8-R"_s, u"KOI8-U"_s, u"windows-1253"_s, u"ISO-8859-7"_s, u"windows-1254"_s, u"ISO-8859-9"_s, u"windows-1255"_s, u"windows-1256"_s, u"windows-1257"_s, u"windows-1258"_s, u"IBM850"_s, u"IBM437"_s, u"macintosh"_s, u"Shift_JIS"_s, u"EUC-JP"_s, u"GB18030"_s, u"Big5"_s, u"EUC-KR"_s})
            if (QStringDecoder(name.toLatin1().constData()).isValid())
                list << name;
        return list;
    }();
    return all;
}

Codec::Read Codec::decode(QByteArrayView bytes, const QString &codec)
{
    Read read;
    const Facts facts = look(bytes);
    if (codec.isEmpty()) {
        read.format = guess(bytes, facts);
    } else {
        read.format = {codec, true};
        const QByteArray mark = bom(read.format);
        read.format.bom = !mark.isEmpty() && bytes.startsWith(mark);
    }
    const QByteArrayView body = bytes.sliced(bom(read.format).size());
    const QString &name = read.format.codec;
    if (name == "UTF-8"_L1) {
        read.text = fromUtf8(body);
        read.strange = facts.strange;
        read.binary = facts.zeros > 0;
    } else if (name == "UTF-16LE"_L1) {
        read.text = fromUtf16<false>(body);
    } else if (name == "UTF-16BE"_L1) {
        read.text = fromUtf16<true>(body);
    } else if (const Table *t = table(name)) {
        QString s(qMin(body.size(), Step), Qt::Uninitialized);
        for (qsizetype i = 0; i < body.size(); i += s.size()) {
            const qsizetype now = qMin(body.size() - i, s.size());
            char16_t *out = reinterpret_cast<char16_t *>(s.data());
            for (qsizetype k = 0; k < now; ++k) {
                out[k] = t->to[uchar(body[i + k])];
                read.strange += QChar(out[k]).isLowSurrogate();
            }
            read.text.append(QStringView(out, now));
        }
        read.binary = facts.zeros > 0;
    } else {
        QStringDecoder decoder(name.toLatin1().constData(), QStringDecoder::Flag::ConvertInitialBom);
        if (!decoder.isValid())
            return read;
        for (qsizetype i = 0; i < body.size(); i += Step)
            read.text.append(QString(decoder(body.sliced(i, qMin(Step, body.size() - i)))));
        read.binary = facts.zeros > 0 && !name.startsWith("UTF-32"_L1);
    }
    read.ok = sameBytes(read, bytes);
    if (!read.ok && codec.isEmpty()) // a mark that lied: UTF-8 with what is strange in it takes any bytes
        return decode(bytes, u"UTF-8"_s);
    return read;
}

bool Codec::encode(const Text &text, const Format &format, const Sink &sink, qint64 *bad)
{
    if (bad)
        *bad = -1;
    if (const QByteArray mark = bom(format); !mark.isEmpty() && !sink(mark))
        return false;
    const auto fail = [&](qint64 at) {
        if (bad)
            *bad = at;
        return false;
    };
    const QString &name = format.codec;
    QByteArray out;
    if (name == "UTF-8"_L1) {
        for (qsizetype i = 0; i < text.pieces(); ++i) {
            const QStringView s = text.piece(i);
            const char16_t *p = s.utf16();
            const qsizetype n = s.size();
            out.resize(n * 3);
            uchar *start = reinterpret_cast<uchar *>(out.data()), *o = start;
            for (qsizetype k = 0; k < n; ++k) {
                const char16_t c = p[k];
                if (c < 0x80) {
                    *o++ = c;
                } else if (c < 0x800) {
                    *o++ = 0xC0 | c >> 6;
                    *o++ = 0x80 | (c & 0x3F);
                } else if (QChar(c).isHighSurrogate() && k + 1 < n && QChar(p[k + 1]).isLowSurrogate()) { // never in two pieces
                    const char32_t u = QChar::surrogateToUcs4(c, p[++k]);
                    *o++ = 0xF0 | u >> 18;
                    *o++ = 0x80 | (u >> 12 & 0x3F);
                    *o++ = 0x80 | (u >> 6 & 0x3F);
                    *o++ = 0x80 | (u & 0x3F);
                } else if (isStrange(c)) {
                    *o++ = c - 0xDC00;
                } else if (QChar(c).isSurrogate()) {
                    return fail(text.startOf(i) + k);
                } else {
                    *o++ = 0xE0 | c >> 12;
                    *o++ = 0x80 | (c >> 6 & 0x3F);
                    *o++ = 0x80 | (c & 0x3F);
                }
            }
            if (!sink(QByteArrayView(start, o - start)))
                return false;
        }
        return true;
    }
    if (name == "UTF-16LE"_L1 || name == "UTF-16BE"_L1) {
        const int high = name.endsWith("BE"_L1) ? 0 : 1;
        for (qsizetype i = 0; i < text.pieces(); ++i) {
            const QStringView s = text.piece(i);
            out.resize(s.size() * 2);
            for (qsizetype k = 0; k < s.size(); ++k) {
                out[2 * k + high] = char(s[k].unicode() >> 8);
                out[2 * k + 1 - high] = char(s[k].unicode() & 0xFF);
            }
            if (!sink(out))
                return false;
        }
        return true;
    }
    if (const Table *t = table(name)) {
        for (qsizetype i = 0; i < text.pieces(); ++i) {
            const QStringView s = text.piece(i);
            out.resize(s.size());
            for (qsizetype k = 0; k < s.size(); ++k) {
                const char16_t c = s[k].unicode();
                if (c < 0x80) {
                    out[k] = char(c);
                } else if (const auto it = t->from.constFind(c); it != t->from.constEnd()) {
                    out[k] = char(*it);
                } else {
                    return fail(text.startOf(i) + k);
                }
            }
            if (!sink(out))
                return false;
        }
        return true;
    }
    QStringEncoder encoder(name.toLatin1().constData());
    if (!encoder.isValid())
        return false;
    for (qsizetype i = 0; i < text.pieces(); ++i) {
        const QStringView s = text.piece(i);
        out = encoder(s);
        if (encoder.hasError()) { // which letter it was
            for (qsizetype k = 0; k < s.size(); ++k) {
                const int size = s[k].isHighSurrogate() && k + 1 < s.size() ? 2 : 1;
                QStringEncoder one(name.toLatin1().constData());
                const QByteArray tried = one(s.sliced(k, size));
                if (one.hasError())
                    return fail(text.startOf(i) + k);
                k += size - 1;
            }
            return fail(text.startOf(i));
        }
        if (!sink(out))
            return false;
    }
    return true;
}
