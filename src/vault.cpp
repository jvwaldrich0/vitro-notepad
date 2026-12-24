// SPDX-License-Identifier: GPL-3.0-or-later
#include "vault.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUuid>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

static constexpr auto Magic = "vitro-notepad 1\n"_L1;

QString Vault::place()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/vitro-notepad/unsaved"_L1;
}

Vault::Vault(const QString &folder)
    : m_folder(folder.isEmpty() ? place() : folder)
{
}

Vault::~Vault()
{
    if (m_lock < 0)
        return;
    // empty, it goes; else it waits for the next start
    if (QDir(m_own).entryList(QDir::Files | QDir::Hidden).size() == 1 && QFile::remove(m_own + "/lock"_L1))
        QDir().rmdir(m_own);
    ::close(m_lock);
}

bool Vault::open(QString *why)
{
    if (m_lock >= 0)
        return true;
    const auto fail = [&] {
        if (why)
            *why = QString::fromLocal8Bit(std::strerror(errno));
        return false;
    };
    QDir().mkpath(m_folder);
    ::chmod(QFile::encodeName(m_folder).constData(), 0700);
    // it gets its real name only once it is locked, so that nobody takes it for an abandoned one
    const QString name = QUuid::createUuid().toString(QUuid::WithoutBraces), made = m_folder + "/.new-"_L1 + name;
    if (::mkdir(QFile::encodeName(made).constData(), 0700))
        return fail();
    m_lock = ::open(QFile::encodeName(made + "/lock"_L1).constData(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (m_lock < 0 || ::flock(m_lock, LOCK_EX | LOCK_NB) || ::rename(QFile::encodeName(made).constData(), QFile::encodeName(m_folder + u'/' + name).constData())) {
        fail();
        if (m_lock >= 0)
            ::close(std::exchange(m_lock, -1));
        QDir(made).removeRecursively();
        return false;
    }
    m_own = m_folder + u'/' + name;
    return true;
}

QList<Vault::Kept> Vault::adopt()
{
    QList<Kept> all;
    if (m_lock < 0)
        return all;
    for (const QString &name : QDir(m_folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time | QDir::Reversed)) {
        const QString theirs = m_folder + u'/' + name;
        if (theirs == m_own || name == "damaged"_L1)
            continue;
        const int lock = ::open(QFile::encodeName(theirs + "/lock"_L1).constData(), O_RDWR | O_CLOEXEC);
        if (lock < 0)
            continue;
        struct stat held, there; // the lock may be of a folder that somebody else has just taken away
        if (!::flock(lock, LOCK_EX | LOCK_NB) && !::fstat(lock, &held) && !::stat(QFile::encodeName(theirs + "/lock"_L1).constData(), &there) && held.st_ino == there.st_ino) {
            for (const QString &id : QDir(theirs).entryList(QDir::Files | QDir::Hidden, QDir::Name)) {
                if (id == "lock"_L1)
                    continue;
                if (id.startsWith(u'.')) { // it was being written: the one before it is whole
                    QFile::remove(theirs + u'/' + id);
                    continue;
                }
                if (::rename(QFile::encodeName(theirs + u'/' + id).constData(), QFile::encodeName(file(id)).constData()))
                    continue;
                QFile kept(file(id));
                QJsonParseError error{};
                QJsonObject about;
                if (kept.open(QIODevice::ReadOnly) && kept.readLine() == Magic)
                    about = QJsonDocument::fromJson(kept.readLine(), &error).object();
                if (about.isEmpty())
                    setAside(id);
                else
                    all.append({id, about});
            }
            QFile::remove(theirs + "/lock"_L1);
            QDir().rmdir(theirs); // stays if something is still in it
        }
        ::close(lock);
    }
    std::ranges::stable_sort(all, {}, [](const Kept &kept) { return kept.about["order"_L1].toDouble(); });
    return all;
}

bool Vault::write(const QString &id, qint64 revision, const QJsonObject &about, const Text &text, QString *why)
{
    const QMutexLocker lock(&m_mutex);
    if (m_lock < 0) {
        if (why)
            *why = QString::fromLocal8Bit(std::strerror(EACCES));
        return false;
    }
    if (const auto it = m_revisions.constFind(id); it != m_revisions.constEnd() && *it >= revision)
        return true;
    const QByteArray name = QFile::encodeName(m_own + "/."_L1 + id);
    const int fd = ::open(name.constData(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool good = fd >= 0;
    const auto put = [&](const char *data, qint64 size) {
        while (good && size > 0) {
            const ssize_t n = ::write(fd, data, size);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                good = false;
                break;
            }
            data += n;
            size -= n;
        }
    };
    QJsonObject full = about;
    full["size"_L1] = double(text.size());
    const QByteArray head = QByteArray(Magic.data(), Magic.size()) + QJsonDocument(full).toJson(QJsonDocument::Compact) + '\n';
    put(head.constData(), head.size());
    for (qsizetype i = 0; good && i < text.pieces(); ++i) // as it is in the memory: quick, and nothing to convert wrongly
        put(reinterpret_cast<const char *>(text.piece(i).utf16()), text.piece(i).size() * 2);
    good = good && !::fdatasync(fd);
    int error = errno;
    if (fd >= 0 && ::close(fd) && good) {
        good = false;
        error = errno;
    }
    if (good && ::rename(name.constData(), QFile::encodeName(file(id)).constData())) {
        good = false;
        error = errno;
    }
    if (!good) {
        ::unlink(name.constData());
        if (why)
            *why = QString::fromLocal8Bit(std::strerror(error));
        return false;
    }
    m_revisions[id] = revision;
    return true;
}

bool Vault::read(const QString &id, Text *text) const
{
    QFile kept(file(id));
    if (!kept.open(QIODevice::ReadOnly) || kept.readLine() != Magic)
        return false;
    const qint64 size = QJsonDocument::fromJson(kept.readLine()).object()["size"_L1].toDouble(-1);
    if (size < 0 || kept.size() - kept.pos() != size * 2)
        return false;
    QString s(qMin<qint64>(size, 1 << 20), Qt::Uninitialized);
    for (qint64 left = size; left > 0;) {
        const qint64 now = qMin<qint64>(left, s.size());
        if (kept.read(reinterpret_cast<char *>(s.data()), now * 2) != now * 2)
            return false;
        text->append(QStringView(s).first(now));
        left -= now;
    }
    return true;
}

void Vault::drop(const QString &id, qint64 revision)
{
    const QMutexLocker lock(&m_mutex);
    if (const auto it = m_revisions.constFind(id); m_lock < 0 || (it != m_revisions.constEnd() && *it > revision))
        return;
    m_revisions[id] = revision;
    QFile::remove(file(id));
}

void Vault::setAside(const QString &id)
{
    const QMutexLocker lock(&m_mutex);
    QDir().mkpath(m_folder + "/damaged"_L1);
    ::chmod(QFile::encodeName(m_folder + "/damaged"_L1).constData(), 0700);
    QFile::rename(file(id), m_folder + "/damaged/"_L1 + id);
}
