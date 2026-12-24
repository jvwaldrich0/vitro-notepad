// SPDX-License-Identifier: GPL-3.0-or-later
#include "notepad.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUuid>

using namespace Qt::StringLiterals;

Notepad::Notepad(const QString &vault, QObject *parent)
    : QAbstractListModel(parent)
    , m_vault(vault)
{
    m_recent = QSettings().value("recent"_L1).toStringList();
    m_check.setSingleShot(true);
    m_check.setInterval(150);
    connect(&m_check, &QTimer::timeout, this, &Notepad::checkFiles);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_check, qOverload<>(&QTimer::start));
}

Notepad::~Notepad()
{
    qDeleteAll(m_docs);
    QThreadPool::globalInstance()->waitForDone(); // they use the vault
}

QVariant Notepad::data(const QModelIndex &index, int role) const
{
    return role == Qt::UserRole ? QVariant::fromValue(m_docs.value(index.row())) : QVariant();
}

void Notepad::start(const QStringList &paths, qint64 line)
{
    QString why;
    if (!m_vault.open(&why)) {
        m_unprotected = why.isEmpty() ? u"?"_s : why;
        Q_EMIT unprotectedChanged();
    }
    const auto kept = m_vault.adopt();
    for (const Vault::Kept &one : kept) {
        Document *doc = make();
        insert(doc, false);
        doc->restore(one);
    }
    if (!kept.isEmpty())
        QMetaObject::invokeMethod(this, [this, n = kept.size()] { Q_EMIT cameBack(n); }, Qt::QueuedConnection);
    for (const QString &path : paths)
        openPath(path, line);
    if (m_docs.isEmpty())
        add();
    if (paths.isEmpty())
        setCurrent(m_docs.size() - 1);
}

Document *Notepad::make()
{
    auto *doc = new Document(&m_vault, this);
    connect(doc, &Document::failed, this, [this, doc](const QString &what, const QString &why, double at) { Q_EMIT failed(doc, what, why, at); });
    connect(doc, &Document::unopened, this, [this, doc](const QString &what, const QString &why) {
        const QString name = doc->title();
        m_recent.removeAll(doc->path());
        Q_EMIT recentChanged();
        take(m_docs.indexOf(doc));
        Q_EMIT unopened(name, what, why);
    });
    connect(doc, &Document::saved, this, [this, doc](const QString &path) {
        remember(path);
        m_watcher.addPath(path);
        Q_EMIT saved(doc, path);
    });
    connect(doc, &Document::loaded, this, [this, doc] {
        if (!doc->path().isEmpty())
            m_watcher.addPath(doc->path());
    });
    connect(doc, &Document::replaced, this, &Notepad::replaced);
    connect(doc, &Document::modifiedChanged, this, &Notepad::unsavedChanged);
    connect(doc, &Document::notKept, this, [this](const QString &why) {
        m_unprotected = why;
        Q_EMIT unprotectedChanged();
    });
    connect(doc, &Document::kept, this, [this] {
        if (m_unprotected.isEmpty())
            return;
        m_unprotected.clear();
        Q_EMIT unprotectedChanged();
    });
    return doc;
}

void Notepad::insert(Document *doc, bool show)
{
    beginInsertRows({}, m_docs.size(), m_docs.size());
    m_docs.append(doc);
    endInsertRows();
    order();
    Q_EMIT countChanged();
    if (show || m_current < 0)
        setCurrent(m_docs.size() - 1);
}

void Notepad::take(int i)
{
    if (i < 0 || i >= m_docs.size())
        return;
    Document *doc = m_docs[i];
    beginRemoveRows({}, i, i);
    m_docs.removeAt(i);
    endRemoveRows();
    if (!doc->path().isEmpty())
        m_watcher.removePath(doc->path());
    if (m_docs.isEmpty()) {
        m_current = -1;
        insert(make(), true);
    } else {
        m_current = qMin(m_current > i ? m_current - 1 : m_current, int(m_docs.size()) - 1);
        Q_EMIT currentChanged();
    }
    order();
    Q_EMIT countChanged();
    Q_EMIT unsavedChanged();
    doc->deleteLater();
}

void Notepad::order()
{
    for (int i = 0; i < m_docs.size(); ++i)
        m_docs[i]->setOrder(i);
}

void Notepad::setCurrent(int current)
{
    current = qBound(0, current, int(m_docs.size()) - 1);
    if (current == m_current)
        return;
    m_current = current;
    Q_EMIT currentChanged();
}

int Notepad::unsaved() const
{
    return std::ranges::count_if(m_docs, [](const Document *doc) { return doc->modified(); });
}

Document *Notepad::add()
{
    Document *doc = make();
    insert(doc, true);
    return doc;
}

void Notepad::open(const QUrl &url)
{
    if (url.isLocalFile())
        openPath(url.toLocalFile());
    else
        Q_EMIT unopened(url.toDisplayString(), u"remote"_s, {});
}

Document *Notepad::openPath(const QString &given, qint64 line)
{
    const QString path = QDir::cleanPath(QFileInfo(given).absoluteFilePath()), real = QFileInfo(path).canonicalFilePath();
    for (int i = 0; i < m_docs.size(); ++i) {
        const QString other = m_docs[i]->path();
        if (!other.isEmpty() && (other == path || (!real.isEmpty() && QFileInfo(other).canonicalFilePath() == real))) { // it is open
            setCurrent(i);
            if (line > 0 && !m_docs[i]->busy())
                m_docs[i]->goTo(line);
            return m_docs[i];
        }
    }
    const int blank = document() && document()->empty() ? m_current : -1;
    Document *doc = make();
    doc->load(path, {}, line);
    insert(doc, true);
    if (blank >= 0)
        take(blank);
    if (!real.isEmpty())
        remember(path);
    return doc;
}

bool Notepad::close(int i)
{
    Document *doc = m_docs.value(i);
    if (!doc || doc->saving())
        return false;
    if (!doc->path().isEmpty()) {
        m_closed.removeAll(doc->path());
        m_closed.append(doc->path());
    }
    doc->forget();
    take(i);
    return true;
}

void Notepad::move(int from, int to)
{
    if (from == to || from < 0 || to < 0 || from >= m_docs.size() || to >= m_docs.size())
        return;
    Document *shown = document();
    beginMoveRows({}, from, from, {}, to > from ? to + 1 : to);
    m_docs.move(from, to);
    endMoveRows();
    order();
    m_current = m_docs.indexOf(shown);
    Q_EMIT currentChanged();
}

void Notepad::reopen()
{
    if (!m_closed.isEmpty())
        openPath(m_closed.takeLast());
}

void Notepad::remember(const QString &path)
{
    m_recent.removeAll(path);
    m_recent.prepend(path);
    m_recent = m_recent.first(qMin<qsizetype>(12, m_recent.size()));
    QSettings().setValue("recent"_L1, m_recent);
    Q_EMIT recentChanged();
}

void Notepad::forgetRecent()
{
    m_recent.clear();
    QSettings().remove("recent"_L1);
    Q_EMIT recentChanged();
}

void Notepad::newWindow() const
{
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {u"--new-window"_s});
}

void Notepad::saveAs(Document *doc, const QUrl &url)
{
    if (!doc || !url.isLocalFile())
        return;
    const QString path = url.toLocalFile();
    for (const Document *other : std::as_const(m_docs)) {
        if (other != doc && other->path() == path) { // two tabs of one file would write over each other
            Q_EMIT failed(doc, u"open"_s, {}, -1);
            return;
        }
    }
    doc->save(path, true); // the dialog has asked
}

QUrl Notepad::folder() const
{
    for (const QString &path : {document() ? document()->path() : QString(), m_recent.value(0)})
        if (!path.isEmpty() && QFileInfo(QFileInfo(path).path()).isDir())
            return QUrl::fromLocalFile(QFileInfo(path).path());
    return QUrl::fromLocalFile(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
}

void Notepad::showFolder(Document *doc) const
{
    QDBusMessage message = QDBusMessage::createMethodCall(u"org.freedesktop.FileManager1"_s, u"/org/freedesktop/FileManager1"_s, u"org.freedesktop.FileManager1"_s, u"ShowItems"_s);
    message << QStringList{QUrl::fromLocalFile(doc->path()).toString(QUrl::FullyEncoded)} << QString();
    QDBusConnection::sessionBus().send(message);
}

void Notepad::copyPath(Document *doc) const
{
    QGuiApplication::clipboard()->setText(doc->path());
}

QString Notepad::flush()
{
    if (std::ranges::any_of(m_docs, &Document::saving)) {
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::sendPostedEvents(qApp, QEvent::MetaCall);
    }
    QString why;
    for (Document *doc : std::as_const(m_docs))
        if (QString one; !doc->keepNow(&one))
            why = one.isEmpty() ? u"?"_s : one;
    return why;
}

void Notepad::checkFiles()
{
    for (Document *doc : std::as_const(m_docs)) {
        doc->check();
        if (!doc->path().isEmpty() && !m_watcher.files().contains(doc->path())) // it was replaced by another one
            m_watcher.addPath(doc->path());
    }
}

bool Notepad::note(const QString &text)
{
    Document *doc = make();
    doc->insertWhole(text);
    const int blank = document() && document()->empty() ? m_current : -1;
    insert(doc, blank >= 0 || QGuiApplication::applicationState() != Qt::ApplicationActive);
    if (blank >= 0)
        take(blank);
    Q_EMIT noted();
    return doc->keepNow();
}

bool Notepad::leaveNote(const QString &text, const QString &place)
{
    Vault vault(place);
    return vault.open() && vault.write(QUuid::createUuid().toString(QUuid::WithoutBraces), 1, {{"path"_L1, QString()}, {"cursor"_L1, double(text.size())}, {"order"_L1, 1000}}, Text(text));
}
