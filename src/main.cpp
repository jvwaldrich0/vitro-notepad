// SPDX-License-Identifier: GPL-3.0-or-later
#include "access.h"
#include "editor.h"
#include "notepad.h"

#include <KWindowSystem>
#include <QApplication>
#include <QCommandLineParser>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QIcon>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QTranslator>
#include <csignal>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

static const QString Service = QStringLiteral(APP_ID), Path = u"/Notepad"_s, Interface = QStringLiteral(APP_ID);

// What other starts of the app, and the Dynamic Island, ask of the one that runs.
class Remote : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", APP_ID)

public:
    explicit Remote(Notepad *pad)
        : m_pad(pad)
    {
    }
    QWindow *window = nullptr;

public Q_SLOTS:
    Q_SCRIPTABLE void Open(const QStringList &paths, qlonglong line, const QString &token)
    {
        for (const QString &path : paths)
            m_pad->openPath(path, line);
        if (!window)
            return;
        if (window->visibility() == QWindow::Minimized)
            window->showNormal();
        if (!token.isEmpty())
            KWindowSystem::setCurrentXdgActivationToken(token);
        KWindowSystem::activateWindow(window);
    }
    Q_SCRIPTABLE bool Note(const QString &text) { return !text.trimmed().isEmpty() && m_pad->note(text); }

private:
    Notepad *const m_pad;
};

static QDBusMessage call(const QString &method, const QVariantList &arguments)
{
    QDBusMessage message = QDBusMessage::createMethodCall(Service, Path, Interface, method);
    message.setArguments(arguments);
    message.setAutoStartService(false);
    return QDBusConnection::sessionBus().call(message, QDBus::Block, 4000);
}

static bool running()
{
    const QDBusConnection bus = QDBusConnection::sessionBus();
    return bus.isConnected() && bus.interface()->isServiceRegistered(Service);
}

// vitro-notepad --note: keeps what comes in as a new note, without a window.
static int takeNote(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly))
        return 1;
    const QString text = QString::fromUtf8(in.read(16 << 20));
    if (text.trimmed().isEmpty())
        return 1;
    if (running()) {
        const QDBusMessage reply = call(u"Note"_s, {text});
        if (reply.type() == QDBusMessage::ReplyMessage && reply.arguments().value(0).toBool())
            return 0;
    }
    return Notepad::leaveNote(text) ? 0 : 1;
}

static int s_signal[2];

int main(int argc, char *argv[])
{
    if (argc == 2 && !qstrcmp(argv[1], "--note"))
        return takeNote(argc, argv);

    const QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN", qEnvironmentVariable("DESKTOP_STARTUP_ID"));
    QApplication app(argc, argv); // the file dialog of KDE is only for programs with widgets
    app.setOrganizationName(u"vitro-notepad"_s);
    app.setApplicationName(u"vitro-notepad"_s);
    app.setApplicationVersion(QStringLiteral(APP_VERSION));
    app.setDesktopFileName(QStringLiteral(APP_ID));
    app.setApplicationDisplayName(u"Vitro Notepad"_s);
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral(APP_ID), QIcon(u":/icon.svg"_s)));

    QTranslator translator;
    if (translator.load(QLocale(), u"vitro-notepad"_s, u"_"_s, u":/i18n"_s))
        app.installTranslator(&translator);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(u"file"_s, QCoreApplication::translate("main", "The files to open. +12 before them goes to line 12."), u"[+line] [file...]"_s);
    const QCommandLineOption another(u"new-window"_s, QCoreApplication::translate("main", "Open another window"));
    const QCommandLineOption note(u"note"_s, QCoreApplication::translate("main", "Keep the text of the standard input as a new note, without a window"));
    parser.addOptions({another, note});
    parser.process(app);

    QStringList paths;
    qint64 line = 0;
    for (const QString &given : parser.positionalArguments()) {
        bool number = false;
        if (const qint64 n = given.startsWith(u'+') ? given.sliced(1).toLongLong(&number) : 0; number) {
            line = n;
            continue;
        }
        const QUrl url = given.startsWith("file:"_L1) ? QUrl(given) : QUrl();
        paths << QDir::current().absoluteFilePath(url.isLocalFile() ? url.toLocalFile() : given);
    }

    if (!parser.isSet(another) && running() && call(u"Open"_s, {paths, line, token}).type() == QDBusMessage::ReplyMessage)
        return 0;

    Notepad pad;
    Remote remote(&pad);
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.registerObject(Path, &remote, QDBusConnection::ExportScriptableSlots);
    // of two starts at the same time, one gets the name, and the other hands its files over
    if (!bus.registerService(Service) && !parser.isSet(another) && bus.isConnected() && call(u"Open"_s, {paths, line, token}).type() == QDBusMessage::ReplyMessage)
        return 0;
    pad.start(paths, line);

    // the session ends, or somebody asks it to: what isn't saved is kept
    if (!::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s_signal)) {
        auto *notifier = new QSocketNotifier(s_signal[1], QSocketNotifier::Read, &app);
        QObject::connect(notifier, &QSocketNotifier::activated, &app, [&pad] {
            pad.flush();
            QCoreApplication::quit();
        });
        for (const int number : {SIGTERM, SIGINT, SIGHUP}) {
            struct sigaction action = {};
            action.sa_handler = [](int) { [[maybe_unused]] const auto n = ::write(s_signal[0], "x", 1); };
            action.sa_flags = SA_RESTART;
            ::sigaction(number, &action, nullptr);
        }
    }
    QObject::connect(&app, &QGuiApplication::commitDataRequest, &pad, [&pad] { pad.flush(); }, Qt::DirectConnection);
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &pad, [&pad](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive)
            pad.checkFiles();
    });

    installAccess();
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.setInitialProperties({{u"pad"_s, QVariant::fromValue(&pad)}});
    engine.loadFromModule("VitroNotepad", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;
    remote.window = qobject_cast<QWindow *>(engine.rootObjects().first());
    return app.exec();
}

#include "main.moc"
