// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "document.h"

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QUrl>

class QWindow;

// The tabs.
class Notepad : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("one for the window")
    Q_PROPERTY(int current READ current WRITE setCurrent NOTIFY currentChanged)
    Q_PROPERTY(Document *document READ document NOTIFY currentChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int unsaved READ unsaved NOTIFY unsavedChanged)
    Q_PROPERTY(QStringList recent READ recent NOTIFY recentChanged)
    Q_PROPERTY(QString unprotected READ unprotected NOTIFY unprotectedChanged) // why unsaved text can't be kept
    Q_PROPERTY(bool canReopen READ canReopen NOTIFY countChanged)

public:
    explicit Notepad(const QString &vault = {}, QObject *parent = nullptr);
    ~Notepad() override;

    void start(const QStringList &paths, qint64 line = 0); // what was left unsaved, then the files
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : m_docs.size(); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return {{Qt::UserRole, "doc"}}; }

    int current() const { return m_current; }
    void setCurrent(int current);
    Document *document() const { return m_docs.value(m_current); }
    Document *at(int i) const { return m_docs.value(i); }
    int count() const { return m_docs.size(); }
    int unsaved() const;
    QStringList recent() const { return m_recent; }
    QString unprotected() const { return m_unprotected; }
    bool canReopen() const { return !m_closed.isEmpty(); }

    Q_INVOKABLE Document *add();
    Q_INVOKABLE void open(const QUrl &url);
    Document *openPath(const QString &path, qint64 line = 0);
    Q_INVOKABLE bool close(int i); // what wasn't saved in it is gone; false while it is being saved
    Q_INVOKABLE int find(Document *doc) const { return m_docs.indexOf(doc); }
    Q_INVOKABLE void move(int from, int to);
    Q_INVOKABLE void reopen();
    Q_INVOKABLE void forgetRecent();
    Q_INVOKABLE void newWindow() const;
    Q_INVOKABLE void saveAs(Document *doc, const QUrl &url);
    Q_INVOKABLE QUrl folder() const; // where a dialog begins
    Q_INVOKABLE void showFolder(Document *doc) const;
    Q_INVOKABLE void copyPath(Document *doc) const;
    Q_INVOKABLE QStringList codecs() const { return Codec::codecs(); }
    Q_INVOKABLE bool validExpression(const QString &what) const { return QRegularExpression(what).isValid(); }
    Q_INVOKABLE QString flush(); // keeps everything that isn't saved; why it couldn't, or nothing
    Q_INVOKABLE void checkFiles();

    bool note(const QString &text); // from outside; true once it is safe
    static bool leaveNote(const QString &text, const QString &vault = {}); // for the next start

Q_SIGNALS:
    void currentChanged();
    void countChanged();
    void unsavedChanged();
    void recentChanged();
    void unprotectedChanged();
    void failed(Document *doc, const QString &what, const QString &why, double at);
    void unopened(const QString &name, const QString &what, const QString &why);
    void saved(Document *doc, const QString &path);
    void replaced(double count);
    void cameBack(int count);
    void noted();

private:
    Document *make();
    void insert(Document *doc, bool show);
    void take(int i);
    void order();
    void remember(const QString &path);

    Vault m_vault;
    QList<Document *> m_docs;
    int m_current = -1;
    QStringList m_recent, m_closed;
    QString m_unprotected;
    QFileSystemWatcher m_watcher;
    QTimer m_check;
};
