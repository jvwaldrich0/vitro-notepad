// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "codec.h"

// Files on the disk: read whole, and replaced in one step.
namespace Disk
{
struct Stamp { // tells whether another program wrote the file
    quint64 device = 0, inode = 0;
    qint64 size = -1, time = 0;
    bool there() const { return size >= 0; }
    bool operator==(const Stamp &) const = default;
};
Stamp stamp(const QString &path);

enum Result { Done, Missing, NotFile, Unreadable, NoMemory, ReadOnly, NoSpace, Changed, BadLetter, Failed, Partial };

struct Loaded {
    Result result = Failed;
    QString why; // of the system
    Codec::Read read;
    Stamp stamp;
    bool writable = true;
};
Loaded load(const QString &path, const QString &codec = {});

struct Saved {
    Result result = Failed;
    QString why;
    Stamp stamp;
    qint64 bad = -1; // the letter that the encoding can't hold
    bool inPlace = false; // the old file was written over, as it couldn't be replaced
};
// Nothing is written if the file isn't the one expected any more, unless force. Before a file that can't be
// replaced in one step is written over, keep has to put the text somewhere safe.
Saved save(const QString &path, const Text &text, const Format &format, const Stamp &expected, bool force, const std::function<bool()> &keep = {});
}
