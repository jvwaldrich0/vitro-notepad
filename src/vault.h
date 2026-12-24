// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "text.h"

#include <QHash>
#include <QJsonObject>
#include <QMutex>

// Where text that wasn't saved is kept, so that it comes back after a crash or after the window was closed.
// Each running app has a folder of its own, locked while it lives: the lock goes away with the process, however it ends.
// Whoever starts next takes what is in folders without an owner, one app only.
class Vault
{
public:
    struct Kept {
        QString id;
        QJsonObject about;
    };

    explicit Vault(const QString &folder = {}); // the usual place without one
    ~Vault();

    bool open(QString *why = nullptr); // makes the folder of this app
    QList<Kept> adopt(); // what others left; now it belongs to this one
    // any thread; a write that is older than the last one of the same text does nothing
    bool write(const QString &id, qint64 revision, const QJsonObject &about, const Text &text, QString *why = nullptr);
    bool read(const QString &id, Text *text) const;
    void drop(const QString &id, qint64 revision);
    void setAside(const QString &id); // it can't be read, but it isn't ours to delete

    static QString place();

private:
    QString file(const QString &id) const { return m_own + u'/' + id; }

    const QString m_folder;
    QString m_own;
    int m_lock = -1;
    mutable QMutex m_mutex;
    QHash<QString, qint64> m_revisions;
};
