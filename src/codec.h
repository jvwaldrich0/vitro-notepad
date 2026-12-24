// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "text.h"

#include <QByteArray>
#include <QStringList>
#include <functional>

// How the text is written in the file.
struct Format {
    QString codec = QStringLiteral("UTF-8");
    bool bom = false;
    bool operator==(const Format &) const = default;
};

// Bytes to text and back, so that the same bytes come out when nothing was edited.
// A byte that means nothing in its encoding becomes a letter from U+DC80 to U+DCFF, which no valid text has,
// is shown as U+FFFD, and goes back as the byte it was (Python calls this "surrogateescape").
namespace Codec
{
struct Read {
    bool ok = false; // the same bytes come out again
    Text text;
    Format format;
    bool binary = false; // it has zeros where a text has none
    qint64 strange = 0; // bytes that mean nothing
};
Read decode(QByteArrayView bytes, const QString &codec = {}); // finds the encoding when none is said

using Sink = std::function<bool(QByteArrayView)>;
// false when the sink gave up, or with *bad at the first letter that the encoding can't hold
bool encode(const Text &text, const Format &format, const Sink &sink, qint64 *bad = nullptr);

QStringList codecs(); // the ones that can be chosen
bool isUnicode(const QString &codec);
inline bool isStrange(QChar c) { return c.unicode() >= 0xDC80 && c.unicode() <= 0xDCFF; }
}
