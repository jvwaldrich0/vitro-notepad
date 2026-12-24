// SPDX-License-Identifier: GPL-3.0-or-later
#include "disk.h"

#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace
{
struct Fd {
    int n = -1;
    ~Fd() { shut(); }
    bool shut()
    {
        const int was = std::exchange(n, -1);
        return was < 0 || ::close(was) == 0;
    }
};

Disk::Stamp stampOf(const struct stat &s)
{
    return {quint64(s.st_dev), quint64(s.st_ino), qint64(s.st_size), qint64(s.st_mtim.tv_sec) * 1'000'000'000 + s.st_mtim.tv_nsec};
}

bool writeAll(int fd, const char *data, qint64 size)
{
    while (size > 0) {
        const ssize_t n = ::write(fd, data, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            if (!n)
                errno = ENOSPC;
            return false;
        }
        data += n;
        size -= n;
    }
    return true;
}

Disk::Result resultOf(int error)
{
    switch (error) {
    case ENOSPC:
    case EDQUOT:
    case EFBIG:
        return Disk::NoSpace;
    case EACCES:
    case EPERM:
    case EROFS:
    case ETXTBSY:
        return Disk::ReadOnly;
    case ENOENT:
    case ENOTDIR:
        return Disk::Missing;
    default:
        return Disk::Failed;
    }
}

QString why(int error)
{
    return QString::fromLocal8Bit(std::strerror(error));
}

qint64 freeMemory()
{
    QFile file(u"/proc/meminfo"_s);
    if (file.open(QIODevice::ReadOnly))
        for (const QByteArray &line : file.readAll().split('\n'))
            if (line.startsWith("MemAvailable:"))
                return line.simplified().split(' ').value(1).toLongLong() * 1024;
    return std::numeric_limits<qint64>::max();
}

// Owner, permissions and other marks of the old file. False if the new one can't be the same.
bool dress(int fd, const char *old, const struct stat &was)
{
    struct stat now;
    if (::fstat(fd, &now) || ((now.st_uid != was.st_uid || now.st_gid != was.st_gid) && ::fchown(fd, was.st_uid, was.st_gid)))
        return false;
    if (::fchmod(fd, was.st_mode & 07777))
        return false;
    QByteArray names(65536, Qt::Uninitialized), value(65536, Qt::Uninitialized);
    const ssize_t size = ::listxattr(old, names.data(), names.size());
    if (size < 0)
        return errno == ENOTSUP;
    for (const char *name = names.constData(); name < names.constData() + size; name += std::strlen(name) + 1) {
        const ssize_t n = ::getxattr(old, name, value.data(), value.size());
        if (std::strncmp(name, "security.", 9) && (n < 0 || ::fsetxattr(fd, name, value.constData(), n, 0)))
            return false;
    }
    return true;
}

void syncFolder(const QByteArray &folder)
{
    const Fd fd{::open(folder.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (fd.n >= 0)
        ::fsync(fd.n);
}
}

Disk::Stamp Disk::stamp(const QString &path)
{
    struct stat s;
    return ::stat(QFile::encodeName(path).constData(), &s) ? Stamp{} : stampOf(s);
}

Disk::Loaded Disk::load(const QString &path, const QString &codec)
{
    Loaded loaded;
    const QByteArray name = QFile::encodeName(path);
    const auto fail = [&](Result result, int error) {
        loaded.result = result;
        loaded.why = why(error);
        return loaded;
    };
    // without O_NONBLOCK a named pipe would wait for ever
    const Fd fd{::open(name.constData(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY)};
    struct stat before;
    if (fd.n < 0)
        return fail(errno == ENOENT || errno == ENOTDIR ? Missing : Unreadable, errno);
    if (::fstat(fd.n, &before))
        return fail(Unreadable, errno);
    if (!S_ISREG(before.st_mode))
        return fail(NotFile, EINVAL);
    if (before.st_size > freeMemory() / 5) // the bytes once and the letters twice, with room for the others
        return fail(NoMemory, ENOMEM);
    QByteArray bytes;
    for (int tries = 0;; ++tries) { // again if someone writes it meanwhile
        bytes.resize(before.st_size + 1);
        qint64 size = 0;
        while (true) {
            if (size == bytes.size())
                bytes.resize(size + qMax<qint64>(65536, size / 8)); // files of /proc say they are empty
            const ssize_t n = ::pread(fd.n, bytes.data() + size, bytes.size() - size, size);
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0)
                return fail(Unreadable, errno);
            if (!n)
                break;
            size += n;
        }
        bytes.truncate(size);
        struct stat after;
        ::fstat(fd.n, &after);
        const bool same = stampOf(before) == stampOf(after);
        before = after;
        if (same || tries == 3)
            break;
    }
    loaded.read = Codec::decode(bytes, codec);
    loaded.result = loaded.read.ok ? Done : BadLetter;
    loaded.stamp = stampOf(before);
    loaded.writable = !::access(name.constData(), W_OK);
    return loaded;
}

Disk::Saved Disk::save(const QString &path, const Text &text, const Format &format, const Stamp &expected, bool force, const std::function<bool()> &keep)
{
    Saved saved;
    const auto fail = [&](Result result, int error) {
        saved.result = result;
        saved.why = error ? why(error) : QString();
        return saved;
    };
    // a link stays a link, also to a file that isn't there yet
    QString target = path;
    for (int i = 0; QFileInfo(target).isSymLink(); ++i) {
        if (i == 40)
            return fail(Failed, ELOOP);
        target = QFileInfo(target).symLinkTarget();
    }
    const QByteArray name = QFile::encodeName(target), folder = QFile::encodeName(QFileInfo(target).absolutePath());

    struct stat was;
    const bool there = !::stat(name.constData(), &was);
    if (!there && errno != ENOENT)
        return fail(resultOf(errno), errno);
    if (there && !S_ISREG(was.st_mode))
        return fail(NotFile, 0);
    if (!force && there && !(stampOf(was) == expected))
        return fail(Changed, 0);
    if (there && ::access(name.constData(), W_OK)) // a new file in its place would be possible, but isn't what was meant
        return fail(ReadOnly, errno);

    int error = 0;
    const auto encodeTo = [&](const Codec::Sink &sink) { return Codec::encode(text, format, sink, &saved.bad); };
    if (!there || was.st_nlink == 1) {
        QByteArray temporary;
        Fd fd;
        for (int i = 0; i < 100 && fd.n < 0; ++i) {
            temporary = folder + "/.vitro-" + QByteArray::number(QRandomGenerator::system()->generate64(), 36);
            fd.n = ::open(temporary.constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, there ? 0600 : 0666);
            error = errno;
            if (fd.n < 0 && error != EEXIST)
                break;
        }
        if (fd.n < 0 && (!there || resultOf(error) != ReadOnly))
            return fail(resultOf(error), error);
        if (fd.n >= 0) {
            const auto drop = [&](Result result, int error) {
                ::unlink(temporary.constData());
                return fail(result, error);
            };
            if (!there || dress(fd.n, name.constData(), was)) {
                const bool written = encodeTo([&](QByteArrayView part) { return writeAll(fd.n, part.data(), part.size()); });
                error = errno;
                if (saved.bad >= 0)
                    return drop(BadLetter, 0);
                struct stat now;
                if (!written || ::fsync(fd.n) || ::fstat(fd.n, &now) || !fd.shut())
                    return drop(resultOf(written ? errno : error), written ? errno : error);
                if (!force && there && !(stamp(target) == expected)) // written while this one was being made
                    return drop(Changed, 0);
                if (there ? ::rename(temporary.constData(), name.constData()) : ::renameat2(AT_FDCWD, temporary.constData(), AT_FDCWD, name.constData(), force ? 0 : RENAME_NOREPLACE)) {
                    error = errno;
                    if (error == EEXIST)
                        return drop(Changed, 0);
                    if (there || force || error != EINVAL || ::rename(temporary.constData(), name.constData())) // some file systems don't know NOREPLACE
                        return drop(resultOf(error), error);
                }
                syncFolder(folder);
                saved.stamp = stampOf(now);
                saved.result = Done;
                return saved;
            }
            ::unlink(temporary.constData());
        }
    }

    // The folder takes no new file, or a new one would lose its owner or its other names: write over the old one.
    saved.inPlace = true;
    QByteArray bytes, old;
    if (!encodeTo([&](QByteArrayView part) { bytes += part; return true; }))
        return fail(saved.bad >= 0 ? BadLetter : Failed, 0);
    if (keep && !keep())
        return fail(NoSpace, 0);
    Fd fd{::open(name.constData(), O_RDWR | O_CLOEXEC)};
    if (fd.n < 0)
        return fail(resultOf(errno), errno);
    old.resize(was.st_size);
    for (qint64 at = 0; at < old.size();) {
        const ssize_t n = ::pread(fd.n, old.data() + at, old.size() - at, at);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return fail(Changed, 0);
        at += n;
    }
    const auto put = [&](const QByteArray &all) {
        return ::lseek(fd.n, 0, SEEK_SET) == 0 && writeAll(fd.n, all.constData(), all.size()) && !::ftruncate(fd.n, all.size()) && !::fsync(fd.n);
    };
    struct stat now;
    if (!put(bytes) || ::fstat(fd.n, &now)) {
        error = errno;
        return fail(put(old) ? resultOf(error) : Partial, error);
    }
    if (!fd.shut())
        return fail(Failed, errno);
    saved.stamp = stampOf(now);
    saved.result = Done;
    return saved;
}
