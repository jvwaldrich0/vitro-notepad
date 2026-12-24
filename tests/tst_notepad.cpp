// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor.h"
#include "notepad.h"

#include <QAccessible>
#include <QAccessibleInterface>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMimeData>
#include <QProcess>
#include <QQuickWindow>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "access.h"

using namespace Qt::StringLiterals;

static QByteArray bytesOf(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(no file)");
}

static bool put(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

static int modeOf(const QString &path)
{
    struct stat s;
    return ::lstat(QFile::encodeName(path).constData(), &s) ? -1 : int(s.st_mode & 07777);
}

static QStringList keptIn(const QString &vault) // the texts of every process, without the locks
{
    QStringList all;
    for (const QString &one : QDir(vault).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden))
        for (const QString &file : QDir(vault + u'/' + one).entryList(QDir::Files | QDir::Hidden))
            if (file != "lock"_L1)
                all << vault + u'/' + one + u'/' + file;
    return all;
}

static bool idle(Notepad &pad) // nothing is read, saved or kept any more
{
    return QTest::qWaitFor([&] {
        for (int i = 0; i < pad.count(); ++i)
            if (pad.at(i)->busy() || pad.at(i)->saving())
                return false;
        return true;
    }, 20'000);
}

// ---- what the process that is killed does

static int child(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    const QString what = QString::fromLatin1(argv[2]), vault = QFile::decodeName(argv[3]);
    const auto say = [](const QByteArray &line) {
        ::fputs(line.constData(), stdout);
        ::fputc('\n', stdout);
        ::fflush(stdout);
    };
    if (what == "adopt"_L1) { // takes what is there, holds it, tells what it has
        Vault mine(vault);
        if (!mine.open())
            return 1;
        for (const Vault::Kept &kept : mine.adopt()) {
            Text text;
            say(mine.read(kept.id, &text) ? text.all().toUtf8() : "(broken)"_ba);
        }
        say("done");
        return app.exec();
    }
    Notepad pad(vault);
    pad.start(argc > 4 ? QStringList{QFile::decodeName(argv[4])} : QStringList());
    if (what == "write"_L1) { // one text in a file and one that never had one
        idle(pad);
        if (argc > 4) {
            pad.document()->edit(0, 0, u"changed "_s);
            pad.add();
        }
        pad.document()->edit(0, 0, u"never saved, olá 🌊\r\nsecond"_s);
        QTimer::singleShot(1500, &app, [&] { say("ready"); });
        return app.exec();
    }
    // counts without a pause until it is killed
    int n = 0;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, [&] {
        Document *doc = pad.document();
        doc->edit(doc->text().size(), 0, QString::number(n) + u' ', Document::Typing);
        say(QByteArray::number(n++));
    });
    timer.start(2);
    return app.exec();
}

class TestNotepad : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_n = 0;
    QString fresh() // a folder for each test
    {
        const QString path = m_dir.filePath(QString::number(++m_n));
        QDir().mkpath(path);
        return path;
    }
    std::unique_ptr<QProcess> run(const QStringList &arguments)
    {
        auto process = std::make_unique<QProcess>();
        process->setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process->start(QCoreApplication::applicationFilePath(), QStringList{u"--child"_s} + arguments);
        return process;
    }
    static QString waitFor(QProcess &process, const QByteArray &line, int ms = 20'000)
    {
        QByteArray got;
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < ms) {
            process.waitForReadyRead(200);
            got += process.readAllStandardOutput();
            if (("\n" + got).contains("\n" + line + "\n"))
                return QString::fromUtf8(got);
        }
        return {};
    }

private Q_SLOTS:
    void initTestCase() { QVERIFY(m_dir.isValid()); }

    // ---- the pieces of the text

    void pieces()
    {
        for (const uint seed : {1u, 2u, 3u, 4u}) {
            QRandomGenerator random(seed);
            const QStringList bits{u"a"_s, u"\n"_s, u"\r\n"_s, u"\r"_s, u"🌊"_s, u"olá mundo "_s, QString(9000, u'x'), QString(3000, u'\r'), u"line\r\n"_s.repeated(4000), u"🌊"_s.repeated(20000)};
            QString plain;
            Text text;
            Text before;
            QString plainBefore;
            for (int i = 0; i < 700; ++i) {
                qint64 pos = random.bounded(plain.size() + 1), size = random.bounded(4) ? random.bounded(20) : random.bounded(120'000);
                if (plain.size() > 1'500'000)
                    size = 700'000;
                size = qMin(size, plain.size() - pos);
                const QString with = random.bounded(3) ? bits[random.bounded(bits.size())] : QString();
                plain.replace(pos, size, with);
                text.replace(pos, size, with);
                QVERIFY2(text.sound(), qPrintable(QString::number(i)));
                QCOMPARE(text.size(), plain.size());
                if (i % 50 == 0) {
                    QVERIFY(text.all() == plain);
                    before = text;
                    plainBefore = plain;
                }
                const qint64 at = random.bounded(plain.size() + 1), n = random.bounded(100);
                QCOMPARE(text.mid(at, n), plain.mid(at, n));
                if (at < plain.size())
                    QCOMPARE(text.at(at), plain[at]);
            }
            QVERIFY(text.all() == plain);
            QVERIFY(before.all() == plainBefore); // a copy isn't touched by later edits
            // lines, as counted by hand
            QList<std::pair<qint64, qint64>> lines;
            for (qint64 i = 0, start = 0;; ++i) {
                if (i == plain.size()) {
                    lines.append({start, i});
                    break;
                }
                if (plain[i] != u'\n' && plain[i] != u'\r')
                    continue;
                lines.append({start, i});
                i += plain[i] == u'\r' && i + 1 < plain.size() && plain[i + 1] == u'\n';
                start = i + 1;
            }
            QCOMPARE(text.lines(), lines.size());
            for (int i = 0; i < lines.size(); i += 1 + random.bounded(97)) {
                QCOMPARE(text.lineStart(i), lines[i].first);
                QCOMPARE(text.lineEnd(i), lines[i].second);
                QCOMPARE(text.lineOf(lines[i].first), i);
                QCOMPARE(text.lineOf(lines[i].second), i);
                qint64 end, next;
                text.scan(lines[i].first, &end, &next);
                QCOMPARE(end, lines[i].second);
                QCOMPARE(next, i + 1 < lines.size() ? lines[i + 1].first : plain.size());
            }
        }
    }

    // ---- the same bytes come out

    void sameBytes_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        QTest::addColumn<QString>("codec");
        QTest::addColumn<bool>("bom");
        QTest::addColumn<QString>("ending");
        const auto row = [](const char *name, const QByteArray &bytes, const QString &codec = u"UTF-8"_s, bool bom = false, const QString &ending = u"LF"_s) { QTest::newRow(name) << bytes << codec << bom << ending; };
        row("empty", "");
        row("lf", "one\ntwo\n");
        row("no newline at the end", "one\ntwo");
        row("only newlines", "\n\n\n");
        row("crlf", "one\r\ntwo\r\n", u"UTF-8"_s, false, u"CRLF"_s);
        row("cr", "one\rtwo\r", u"UTF-8"_s, false, u"CR"_s);
        row("mixed", "a\r\nb\nc\rd\r\r\n\n", u"UTF-8"_s, false, u"mixed"_s);
        row("accents", "ol\xC3\xA1 \xF0\x9F\x8C\x8A\n");
        row("bom", "\xEF\xBB\xBFone\n", u"UTF-8"_s, true);
        row("only a bom", "\xEF\xBB\xBF", u"UTF-8"_s, true);
        row("two boms", "\xEF\xBB\xBF\xEF\xBB\xBFx\n", u"UTF-8"_s, true);
        row("bad bytes in utf-8", "ol\xC3\xA1 \xFF\xFE fim\xC3\n");
        row("half letters", "\xC3\xA1\xE2\x82\n\xF0\x9F\x8C\n\xED\xA0\x80\n\xC0\x80\n\xF5\x80\x80\x80", u"windows-1252"_s);
        row("half letters among whole ones", "\xC3\xA1\xC3\xA1\xC3\xA1\xE2\x82\n\xF0\x9F\x8C\n\xED\xA0\x80\n\xC0\x80\n");
        row("latin", "ol\xE1 S\xE3o Paulo\n", u"windows-1252"_s);
        row("latin with a hole", "\x81\x8D caf\xE9\n", u"windows-1252"_s);
        row("utf-16 le", QByteArray("\xFF\xFEo\0l\0\xE1\0\r\0\n\0", 12), u"UTF-16LE"_s, true, u"CRLF"_s);
        row("utf-16 be", QByteArray("\xFE\xFF\0o\0l\0\xE1\0\n", 10), u"UTF-16BE"_s, true);
        row("utf-16 without a mark", QByteArray("h\0e\0l\0l\0o\0\n\0", 12), u"UTF-16LE"_s);
        row("utf-16 with half a pair", QByteArray("\xFF\xFE\x3C\xD8" "a\0\n\0", 8), u"UTF-16LE"_s, true);
        row("utf-16 cut in the middle", QByteArray("\xFF\xFEo\0l", 5));
        row("utf-32", QByteArray("\xFF\xFE\0\0o\0\0\0\n\0\0\0", 12), u"UTF-32LE"_s, true);
        row("zeros", QByteArray("a\0b\0\0c\n\x01\x02", 9));
        QByteArray all;
        for (int i = 0; i < 4096; ++i)
            all += char(i * 7 + i / 256);
        QTest::newRow("every byte") << all << u"UTF-8"_s << false << u"mixed"_s;
    }
    void sameBytes()
    {
        QFETCH(QByteArray, bytes);
        QFETCH(QString, codec);
        QFETCH(bool, bom);
        QFETCH(QString, ending);
        const QString dir = fresh(), path = dir + "/a.txt"_L1;
        QVERIFY(put(path, bytes));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        QCOMPARE(doc->path(), path);
        QCOMPARE(doc->codec(), codec);
        QCOMPARE(doc->bom(), bom);
        QCOMPARE(doc->ending(), ending);
        QVERIFY(!doc->modified());
        QSignalSpy saved(doc, &Document::saved);
        doc->save(path);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(bytesOf(path), bytes);
        // and one letter in front changes only that
        doc->unlock();
        doc->edit(0, 0, u"Z"_s);
        QVERIFY(doc->modified());
        doc->undo();
        QVERIFY(!doc->modified());
        doc->save(path);
        QTRY_COMPARE(saved.size(), 2);
        QCOMPARE(bytesOf(path), bytes);
    }

    void anyBytes() // whatever is in a file and however it is read: the same comes out, or it isn't opened that way
    {
        QRandomGenerator random(7);
        const QList<QByteArray> bits{"a", "\n", "\r", "\r\n", "\xC3\xA1", "\xC3", "\xE2\x82\xAC", "\xE2\x82", "\xF0\x9F\x8C\x8A", "\xF0\x9F", "\xFF", "\xFE", "\x80", QByteArray(1, '\0'), "\xEF\xBB\xBF", "\xED\xB2\x80", "\x1B$B", "\x93\xFA"};
        for (int i = 0; i < 400; ++i) {
            QByteArray bytes;
            for (int k = random.bounded(60); k > 0; --k)
                bytes += random.bounded(3) ? bits[random.bounded(bits.size())] : QByteArray(1, char(random.bounded(256)));
            for (const QString &codec : QStringList{QString()} + Codec::codecs()) {
                const Codec::Read read = Codec::decode(bytes, codec);
                if (codec.isEmpty() || codec == "UTF-8"_L1 || codec.startsWith("windows"_L1) || codec.startsWith("ISO"_L1))
                    QVERIFY2(read.ok, qPrintable(codec + u' ' + QString::fromLatin1(bytes.toHex())));
                if (!read.ok)
                    continue;
                QByteArray out;
                QVERIFY(Codec::encode(read.text, read.format, [&](QByteArrayView part) { out += part; return true; }));
                QVERIFY2(out == bytes, qPrintable(codec + u' ' + QString::fromLatin1(bytes.toHex())));
            }
        }
        QVERIFY(Codec::codecs().size() > 15);
    }

    void utf8() // the same letters as Qt reads
    {
        QRandomGenerator random(11);
        QString s;
        for (int i = 0; i < 400'000; ++i) {
            char32_t c = random.bounded(3) ? random.bounded(0x20, 0x7F) : random.bounded(2) ? random.bounded(0x80, 0xD800) : random.bounded(0xE000, 0x110000);
            s += QChar::fromUcs4(c);
        }
        const Codec::Read read = Codec::decode(s.toUtf8());
        QVERIFY(read.ok && !read.strange);
        QVERIFY(read.text.all() == s);
    }

    void letterThatDoesNotFit()
    {
        const QString dir = fresh(), path = dir + "/a.txt"_L1;
        QVERIFY(put(path, "ol\xE1\n"));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        doc->edit(3, 0, u" € 🌊"_s);
        QSignalSpy failed(doc, &Document::failed), saved(doc, &Document::saved);
        doc->save(path);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), u"letter"_s);
        QCOMPARE(failed[0][2].toDouble(), 6); // the euro is in this encoding, the wave isn't
        QCOMPARE(doc->letter(6), u"🌊 (U+1F30A)"_s);
        QCOMPARE(bytesOf(path), "ol\xE1\n"_ba); // nothing was written
        QVERIFY(doc->modified());
        QCOMPARE(QDir(dir).entryList(QDir::Files | QDir::Hidden), QStringList{u"a.txt"_s});
        doc->setFormat(u"UTF-8"_s, false);
        doc->save(path);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(bytesOf(path), u"olá € 🌊\n"_s.toUtf8());
        QVERIFY(!doc->modified());
        // each encoding says where
        for (const QString &codec : {u"ISO-8859-1"_s, u"Shift_JIS"_s, u"KOI8-R"_s}) {
            qint64 bad = -1;
            QVERIFY(!Codec::encode(Text(u"abc\u0E01def"_s), {codec, false}, [](QByteArrayView) { return true; }, &bad));
            QCOMPARE(bad, 3);
        }
    }

    void readInAnotherEncoding()
    {
        const QString dir = fresh(), path = dir + "/a.txt"_L1;
        QVERIFY(put(path, "\xCF\xF0\xE8\xE2\xE5\xF2\n"));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        doc->reload(u"windows-1251"_s);
        QVERIFY(idle(pad));
        QCOMPARE(doc->text().all(), u"Привет\n"_s);
        QVERIFY(!doc->modified());
        QSignalSpy failed(doc, &Document::failed);
        doc->reload(u"UTF-16LE"_s); // seven bytes aren't pairs
        QVERIFY(idle(pad));
        QCOMPARE(failed.size(), 1);
        QCOMPARE(doc->text().all(), u"Привет\n"_s);
        doc->undo();
        QCOMPARE(doc->codec(), u"windows-1252"_s);
    }

    // ---- saving

    void saveKeepsTheFileAsItWas()
    {
        const QString dir = fresh(), real = dir + "/real.txt"_L1, link = dir + "/link.txt"_L1, second = dir + "/second.txt"_L1;
        QVERIFY(put(real, "old\n"));
        QVERIFY(!::chmod(QFile::encodeName(real).constData(), 0640));
        const bool marks = !::setxattr(QFile::encodeName(real).constData(), "user.test", "mark", 4, 0);
        QVERIFY(QFile::link(u"real.txt"_s, link) && QFile::link(u"link.txt"_s, second));
        struct stat before, after;
        ::stat(QFile::encodeName(real).constData(), &before);
        Disk::Loaded loaded = Disk::load(second);
        QCOMPARE(loaded.result, Disk::Done);
        Disk::Saved saved = Disk::save(second, Text(u"new\n"_s), {}, loaded.stamp, false);
        QCOMPARE(saved.result, Disk::Done);
        QVERIFY(!saved.inPlace);
        QVERIFY(QFileInfo(link).isSymLink() && QFileInfo(second).isSymLink() && !QFileInfo(real).isSymLink());
        QCOMPARE(bytesOf(real), "new\n"_ba);
        QCOMPARE(modeOf(real), 0640);
        ::stat(QFile::encodeName(real).constData(), &after);
        QVERIFY(before.st_ino != after.st_ino); // replaced in one step
        QVERIFY(saved.stamp == Disk::stamp(real));
        if (marks) {
            char value[8] = {};
            QCOMPARE(::getxattr(QFile::encodeName(real).constData(), "user.test", value, 8), 4);
        }
        // a link to what isn't there yet makes that file
        QVERIFY(QFile::link(u"later.txt"_s, dir + "/ahead"_L1));
        QCOMPARE(Disk::save(dir + "/ahead"_L1, Text(u"x"_s), {}, {}, false).result, Disk::Done);
        QVERIFY(QFileInfo(dir + "/ahead"_L1).isSymLink());
        QCOMPARE(bytesOf(dir + "/later.txt"_L1), "x"_ba);
        // links in a circle
        QVERIFY(QFile::link(u"b"_s, dir + "/a"_L1) && QFile::link(u"a"_s, dir + "/b"_L1));
        QVERIFY(Disk::save(dir + "/a"_L1, Text(u"x"_s), {}, {}, true).result != Disk::Done);
        QVERIFY(QDir(dir).entryList({u".vitro-*"_s}, QDir::Files | QDir::Hidden).isEmpty());
    }

    void otherNamesOfTheFile() // a hard link still is the same file
    {
        const QString dir = fresh(), a = dir + "/a"_L1, b = dir + "/b"_L1;
        QVERIFY(put(a, "a long old text\n"));
        QVERIFY(!::link(QFile::encodeName(a).constData(), QFile::encodeName(b).constData()));
        bool kept = false;
        const Disk::Saved saved = Disk::save(a, Text(u"new\n"_s), {}, Disk::stamp(a), false, [&] { return kept = true; });
        QCOMPARE(saved.result, Disk::Done);
        QVERIFY(saved.inPlace && kept);
        QCOMPARE(bytesOf(b), "new\n"_ba);
        QVERIFY(saved.stamp == Disk::stamp(a));
        // without a safe place for the text it isn't tried
        QCOMPARE(Disk::save(a, Text(u"newer"_s), {}, Disk::stamp(a), false, [] { return false; }).result, Disk::NoSpace);
        QCOMPARE(bytesOf(a), "new\n"_ba);
    }

    void notAllowed()
    {
        if (!::geteuid())
            QSKIP("root may write everywhere");
        const QString dir = fresh(), file = dir + "/file"_L1, closed = dir + "/closed"_L1;
        QVERIFY(put(file, "old"));
        ::chmod(QFile::encodeName(file).constData(), 0444);
        QCOMPARE(Disk::save(file, Text(u"new"_s), {}, Disk::stamp(file), true).result, Disk::ReadOnly);
        QCOMPARE(bytesOf(file), "old"_ba);
        QCOMPARE(modeOf(file), 0444);
        // a folder that takes no new files: one that may be written is written over, a new one isn't made
        QVERIFY(QDir().mkpath(closed) && put(closed + "/mine"_L1, "old"));
        ::chmod(QFile::encodeName(closed).constData(), 0555);
        const Disk::Saved saved = Disk::save(closed + "/mine"_L1, Text(u"new"_s), {}, Disk::stamp(closed + "/mine"_L1), false);
        const Disk::Saved made = Disk::save(closed + "/new"_L1, Text(u"new"_s), {}, {}, false);
        ::chmod(QFile::encodeName(closed).constData(), 0755);
        QCOMPARE(saved.result, Disk::Done);
        QVERIFY(saved.inPlace);
        QCOMPARE(bytesOf(closed + "/mine"_L1), "new"_ba);
        QCOMPARE(made.result, Disk::ReadOnly);
        QCOMPARE(Disk::save(dir + "/nowhere/a"_L1, Text(u"x"_s), {}, {}, false).result, Disk::Missing);
        QCOMPARE(Disk::save(dir, Text(u"x"_s), {}, {}, true).result, Disk::NotFile);
        QCOMPARE(Disk::load(dir).result, Disk::NotFile);
        ::chmod(QFile::encodeName(file).constData(), 0);
        QCOMPARE(Disk::load(file).result, Disk::Unreadable);
        QVERIFY(!::mkfifo(QFile::encodeName(dir + "/pipe"_L1).constData(), 0600));
        QCOMPARE(Disk::load(dir + "/pipe"_L1).result, Disk::NotFile); // and it doesn't wait for a writer
    }

    void noRoom() // the limit on the size of a file stands for a full disk; the real one is NOTEPAD_SMALL
    {
        const QByteArray small = qgetenv("NOTEPAD_SMALL"); // a folder on a disk of about one megabyte
        const QString dir = small.isEmpty() ? fresh() : QFile::decodeName(small);
        const QString a = dir + "/a"_L1, b = dir + "/b"_L1, c = dir + "/c"_L1;
        const QByteArray old = QByteArray(200'000, 'o');
        QVERIFY(put(a, old) && put(b, old));
        QVERIFY(!::link(QFile::encodeName(b).constData(), QFile::encodeName(c).constData()));
        const Text text(QString(3'000'000, u'n'));
        struct rlimit was;
        ::getrlimit(RLIMIT_FSIZE, &was);
        ::signal(SIGXFSZ, SIG_IGN);
        if (small.isEmpty()) {
            const struct rlimit now{1'000'000, was.rlim_max};
            ::setrlimit(RLIMIT_FSIZE, &now);
        }
        const Disk::Saved whole = Disk::save(a, text, {}, Disk::stamp(a), false), over = Disk::save(b, text, {}, Disk::stamp(b), false);
        const Disk::Saved made = Disk::save(dir + "/new"_L1, text, {}, {}, false);
        ::setrlimit(RLIMIT_FSIZE, &was);
        QCOMPARE(whole.result, Disk::NoSpace);
        QCOMPARE(over.result, Disk::NoSpace);
        QVERIFY(over.inPlace);
        QCOMPARE(made.result, Disk::NoSpace);
        QVERIFY(bytesOf(a) == old);
        QVERIFY(bytesOf(b) == old); // it was put back
        QCOMPARE(QDir(dir).entryList(QDir::Files | QDir::Hidden, QDir::Name), (QStringList{u"a"_s, u"b"_s, u"c"_s}));
    }

    void anotherProgram()
    {
        const QString dir = fresh(), path = dir + "/a.txt"_L1;
        QVERIFY(put(path, "one\ntwo\n"));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        QSignalSpy failed(doc, &Document::failed), saved(doc, &Document::saved);

        doc->edit(0, 0, u"mine "_s);
        QVERIFY(put(path, "theirs, longer\n"));
        doc->save(path);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), u"changed"_s);
        QCOMPARE(bytesOf(path), "theirs, longer\n"_ba);
        QTRY_COMPARE(doc->notice(), u"changed"_s); // it is seen without a save too
        // theirs, and mine is one undo away
        doc->reload();
        QVERIFY(idle(pad));
        QCOMPARE(doc->text().all(), u"theirs, longer\n"_s);
        QVERIFY(!doc->modified());
        doc->undo();
        QCOMPARE(doc->text().all(), u"mine one\ntwo\n"_s);
        QVERIFY(doc->modified());
        doc->save(path);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(bytesOf(path), "mine one\ntwo\n"_ba);

        // replaced by a new file, as editors do; kept, and then saved without another question
        QVERIFY(put(dir + "/b"_L1, "theirs again\n") && !::rename(QFile::encodeName(dir + "/b"_L1).constData(), QFile::encodeName(path).constData()));
        QTRY_COMPARE(doc->notice(), u"changed"_s);
        doc->keepMine();
        QVERIFY(doc->modified());
        doc->save(path);
        QTRY_COMPARE(saved.size(), 2);
        QCOMPARE(bytesOf(path), "mine one\ntwo\n"_ba);

        // deleted: the text here is the only one, so it is kept, and saving makes the file again
        QVERIFY(QFile::remove(path));
        QTRY_COMPARE(doc->notice(), u"gone"_s);
        QVERIFY(doc->modified());
        QTRY_COMPARE(keptIn(dir + "/vault"_L1).size(), 1);
        doc->save(path);
        QTRY_COMPARE(saved.size(), 3);
        QCOMPARE(bytesOf(path), "mine one\ntwo\n"_ba);
        QTRY_VERIFY(keptIn(dir + "/vault"_L1).isEmpty());
        QCOMPARE(failed.size(), 1);
    }

    void newFile() // named in the terminal before it exists
    {
        const QString dir = fresh(), path = dir + "/new.txt"_L1;
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        QCOMPARE(doc->notice(), u"new"_s);
        QVERIFY(!doc->modified() && !QFile::exists(path));
        doc->edit(0, 0, u"hello\n"_s);
        QVERIFY(put(path, "somebody was quicker")); // made meanwhile
        QSignalSpy failed(doc, &Document::failed), saved(doc, &Document::saved);
        doc->save(path);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toString(), u"changed"_s);
        QCOMPARE(bytesOf(path), "somebody was quicker"_ba);
        doc->save(path, true);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(bytesOf(path), "hello\n"_ba);
        QCOMPARE(modeOf(path) & 0600, 0600);
    }

    void typingWhileSaving() // what is typed after the save began isn't taken for saved
    {
        const QString dir = fresh(), path = dir + "/a.txt"_L1;
        QVERIFY(put(path, "x"));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        QSignalSpy saved(doc, &Document::saved);
        doc->edit(1, 0, u"a"_s, Document::Typing);
        doc->save(path);
        doc->edit(2, 0, u"b"_s, Document::Typing);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(bytesOf(path), "xa"_ba);
        QVERIFY(doc->modified());
        doc->undo();
        QVERIFY(!doc->modified());
        // undone and typed again, so there are as many steps as before, but another text
        doc->edit(2, 0, u"c"_s);
        doc->save(path);
        doc->undo();
        doc->edit(2, 0, u"d"_s);
        QTRY_COMPARE(saved.size(), 2);
        QCOMPARE(bytesOf(path), "xac"_ba);
        QVERIFY(doc->modified());
        QCOMPARE(doc->text().all(), u"xad"_s);
        // letters typed after a save don't join the step before it
        doc->save(path);
        QTRY_COMPARE(saved.size(), 3);
        QVERIFY(!doc->modified());
        doc->edit(3, 0, u"e"_s, Document::Typing);
        QVERIFY(doc->modified());
        doc->undo();
        QVERIFY(!doc->modified());
    }

    // ---- nothing is lost

    void killed()
    {
        const QString dir = fresh(), vault = dir + "/vault"_L1, path = dir + "/named.txt"_L1;
        QVERIFY(put(path, "on the disk\n"));
        auto process = run({u"write"_s, vault, path});
        QVERIFY(!waitFor(*process, "ready").isEmpty());
        const QStringList kept = keptIn(vault);
        QCOMPARE(kept.size(), 2);
        for (const QString &file : kept) {
            QCOMPARE(modeOf(file), 0600);
            QCOMPARE(modeOf(QFileInfo(file).path()), 0700);
        }
        QCOMPARE(modeOf(vault), 0700);
        ::kill(process->processId(), SIGKILL);
        process->waitForFinished();
        QCOMPARE(bytesOf(path), "on the disk\n"_ba);

        Notepad pad(vault);
        pad.start({});
        QVERIFY(idle(pad));
        QCOMPARE(pad.count(), 2);
        Document *named = pad.at(0), *note = pad.at(1);
        QCOMPARE(named->path(), path);
        QCOMPARE(named->text().all(), u"changed on the disk\n"_s);
        QCOMPARE(note->text().all(), u"never saved, olá 🌊\r\nsecond"_s);
        QVERIFY(note->path().isEmpty() && named->modified() && note->modified());
        QCOMPARE(named->notice(), QString());
        QCOMPARE(keptIn(vault).size(), 2); // still, until it is saved or thrown away
        QSignalSpy saved(named, &Document::saved);
        named->save(path);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(bytesOf(path), "changed on the disk\n"_ba);
        QTRY_COMPARE(keptIn(vault).size(), 1);
        QVERIFY(pad.close(1));
        QVERIFY(keptIn(vault).isEmpty());
    }

    void killedWhileTyping() // at any moment: what comes back is the text of a moment ago, whole
    {
        const QString dir = fresh();
        std::vector<std::unique_ptr<QProcess>> all;
        QRandomGenerator random(5);
        for (int i = 0; i < 8; ++i)
            all.push_back(run({u"count"_s, dir + u"/v%1"_s.arg(i)}));
        for (int i = 0; i < 8; ++i)
            QVERIFY(!waitFor(*all[i], "400").isEmpty());
        for (int i = 0; i < 8; ++i) {
            QTest::qWait(random.bounded(5, 130));
            all[i]->readAllStandardOutput();
            all[i]->waitForReadyRead(1000);
            const QList<QByteArray> said = all[i]->readAllStandardOutput().trimmed().split('\n');
            ::kill(all[i]->processId(), SIGKILL);
            all[i]->waitForFinished();
            Notepad pad(dir + u"/v%1"_s.arg(i));
            pad.start({});
            QVERIFY(idle(pad));
            QCOMPARE(pad.count(), 1);
            const QStringList back = pad.document()->text().all().split(u' ', Qt::SkipEmptyParts);
            for (int k = 0; k < back.size(); ++k)
                QCOMPARE(back[k], QString::number(k));
            const int lost = said.last().toInt() + 1 - back.size();
            QVERIFY2(back.size() > 100 && lost < 750, qPrintable(u"%1 back, %2 lost"_s.arg(back.size()).arg(lost))); // 500 a second
        }
    }

    void closedWindow() // without a question, and it comes back
    {
        const QString dir = fresh(), vault = dir + "/vault"_L1;
        for (int round = 0; round < 3; ++round) {
            Notepad pad(vault);
            pad.start({});
            QVERIFY(idle(pad));
            QCOMPARE(pad.document()->text().all(), u"abc"_s.first(round));
            pad.document()->edit(round, 0, u"abc"_s.at(round));
            QCOMPARE(pad.flush(), QString());
        }
        Notepad pad(vault);
        pad.start({});
        QVERIFY(idle(pad));
        QCOMPARE(pad.document()->text().all(), u"abc"_s);
        pad.close(0);
        QCOMPARE(pad.flush(), QString());
        QVERIFY(keptIn(vault).isEmpty());
        pad.document()->edit(0, 0, u"x"_s);
        pad.document()->undo(); // empty again: nothing to keep
        QCOMPARE(pad.flush(), QString());
        QVERIFY(keptIn(vault).isEmpty());
    }

    void severalAtOnce() // windows don't touch each other's text, and one that is left is taken by one only
    {
        const QString dir = fresh(), vault = dir + "/vault"_L1;
        Notepad one(vault), two(vault);
        one.start({});
        one.document()->edit(0, 0, u"first"_s);
        QCOMPARE(one.flush(), QString());
        two.start({});
        QCOMPARE(two.count(), 1);
        QVERIFY(two.document()->empty());
        two.document()->edit(0, 0, u"second"_s);
        QCOMPARE(two.flush(), QString());
        QCOMPARE(keptIn(vault).size(), 2);

        const QString left = dir + "/left"_L1;
        for (int i = 0; i < 30; ++i)
            QVERIFY(Notepad::leaveNote(u"note %1"_s.arg(i), left));
        std::vector<std::unique_ptr<QProcess>> all;
        for (int i = 0; i < 8; ++i)
            all.push_back(run({u"adopt"_s, left}));
        QStringList taken;
        for (const auto &process : all)
            taken += waitFor(*process, "done").split(u'\n', Qt::SkipEmptyParts);
        taken.removeAll(u"done"_s);
        QCOMPARE(taken.size(), 30);
        QCOMPARE(QSet<QString>(taken.begin(), taken.end()).size(), 30);
        for (const auto &process : all) {
            ::kill(process->processId(), SIGKILL);
            process->waitForFinished();
        }
        Notepad pad(left); // killed while they had them: still there
        pad.start({});
        QVERIFY(idle(pad));
        QCOMPARE(pad.count(), 30);
    }

    void comesBackToAChangedFile()
    {
        const QString dir = fresh(), vault = dir + "/vault"_L1, a = dir + "/a"_L1, b = dir + "/b"_L1, c = dir + "/c"_L1;
        QVERIFY(put(a, "a") && put(b, "b\r\nb") && put(c, "c"));
        {
            Notepad pad(vault);
            pad.start({a, b, c});
            QVERIFY(idle(pad));
            for (int i = 0; i < 3; ++i)
                pad.at(i)->edit(0, 0, u"new "_s);
            QCOMPARE(pad.flush(), QString());
        }
        QVERIFY(put(a, "someone else") && QFile::remove(b) && put(c, "new c")); // the last one as if it had been saved just before
        Notepad pad(vault);
        pad.start({});
        QVERIFY(idle(pad));
        QCOMPARE(pad.at(0)->notice(), u"changed"_s);
        QCOMPARE(pad.at(0)->text().all(), u"new a"_s);
        QCOMPARE(pad.at(1)->notice(), u"gone"_s);
        QCOMPARE(pad.at(1)->text().all(), u"new b\r\nb"_s);
        QCOMPARE(pad.at(1)->ending(), u"CRLF"_s);
        QVERIFY(!pad.at(2)->modified());
        QTRY_COMPARE(keptIn(vault).size(), 2);
        QSignalSpy failed(pad.at(0), &Document::failed);
        pad.at(0)->save(a);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(bytesOf(a), "someone else"_ba);
    }

    void keptFilesThatAreBroken()
    {
        const QString dir = fresh(), vault = dir + "/vault"_L1;
        QVERIFY(Notepad::leaveNote(u"good"_s, vault) && Notepad::leaveNote(u"cut in the middle"_s, vault) && Notepad::leaveNote(u"another program"_s, vault));
        const QStringList kept = keptIn(vault);
        int broken = 0;
        for (const QString &file : kept) {
            const QByteArray bytes = bytesOf(file);
            if (bytes.contains(QByteArray("c\0u\0t\0", 6)))
                broken += put(file, bytes.chopped(5));
            if (bytes.contains(QByteArray("n\0o\0t\0h\0", 8)))
                broken += put(file, "something else");
        }
        QCOMPARE(broken, 2);
        Notepad pad(vault);
        pad.start({});
        QSignalSpy unopened(&pad, &Notepad::unopened);
        QVERIFY(idle(pad));
        QCOMPARE(pad.count(), 1);
        QCOMPARE(pad.document()->text().all(), u"good"_s);
        QCOMPARE(unopened.size(), 1);
        QCOMPARE(QDir(vault + "/damaged"_L1).entryList(QDir::Files).size(), 2); // not deleted
    }

    void vaultThatCannotBeWritten()
    {
        if (!::geteuid())
            QSKIP("root may write everywhere");
        const QString dir = fresh(), vault = dir + "/vault"_L1;
        ::chmod(QFile::encodeName(dir).constData(), 0555);
        {
            Notepad pad(vault);
            pad.start({});
            QVERIFY(!pad.unprotected().isEmpty()); // it is said, not hidden
            pad.document()->edit(0, 0, u"text"_s);
            QVERIFY(!pad.flush().isEmpty()); // so the window asks before it closes
        }
        ::chmod(QFile::encodeName(dir).constData(), 0755);
        Notepad pad(vault);
        pad.start({});
        QSignalSpy unprotected(&pad, &Notepad::unprotectedChanged);
        pad.document()->edit(0, 0, QString(700'000, u'x'));
        struct rlimit was;
        ::getrlimit(RLIMIT_FSIZE, &was);
        ::signal(SIGXFSZ, SIG_IGN);
        const struct rlimit now{100'000, was.rlim_max};
        ::setrlimit(RLIMIT_FSIZE, &now); // full
        const bool told = QTest::qWaitFor([&] { return !pad.unprotected().isEmpty(); }, 5000);
        const QString why = pad.flush();
        ::setrlimit(RLIMIT_FSIZE, &was);
        QVERIFY(told && !why.isEmpty());
        QCOMPARE(pad.flush(), QString()); // there is room again
        pad.document()->edit(0, 0, u"y"_s);
        QTRY_VERIFY_WITH_TIMEOUT(pad.unprotected().isEmpty(), 15'000);
    }

    // ---- editing

    void undoAndRedo()
    {
        Vault vault(fresh());
        QVERIFY(vault.open());
        QRandomGenerator random(3);
        for (int round = 0; round < 5; ++round) {
            Document doc(&vault);
            doc.insertWhole(u"first line\nsecond\r\nthird 🌊\n"_s);
            QStringList states{doc.text().all()};
            for (int i = 0; i < 300; ++i) {
                const qint64 pos = random.bounded(doc.text().size() + 1), size = random.bounded(3) ? 0 : random.bounded(qMin<qint64>(8, doc.text().size() - pos + 1));
                const QString with = size ? QString() : QStringList{u"a"_s, u" "_s, u"word"_s, u"\r\n"_s, u"🌊"_s}[random.bounded(5)];
                doc.edit(pos, size, with, Document::Kind(random.bounded(3)));
                states << doc.text().all();
            }
            const QString last = doc.text().all();
            while (doc.canUndo()) {
                doc.undo();
                QVERIFY(states.contains(doc.text().all()));
            }
            QCOMPARE(doc.text().all(), states.first());
            while (doc.canRedo())
                doc.redo();
            QCOMPARE(doc.text().all(), last);
        }
        Document doc(&vault); // a word is one step, and so is what was erased
        const QString typed = u"two words"_s;
        for (const QChar c : typed)
            doc.edit(doc.text().size(), 0, c, Document::Typing);
        doc.undo();
        QCOMPARE(doc.text().all(), u"two "_s);
        doc.redo();
        for (int i = 0; i < 4; ++i)
            doc.edit(doc.text().size() - 1, 1, {}, Document::Erasing);
        QCOMPARE(doc.text().all(), u"two w"_s);
        doc.undo();
        QCOMPARE(doc.text().all(), typed);
    }

    void endings()
    {
        const QString dir = fresh(), path = dir + "/a"_L1;
        QVERIFY(put(path, "a\r\nb\nc\rd"));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        doc->setCursor(doc->text().size());
        for (const auto &[name, text] : {std::pair{u"CRLF"_s, u"a\r\nb\r\nc\r\nd"_s}, {u"LF"_s, u"a\nb\nc\nd"_s}, {u"CR"_s, u"a\rb\rc\rd"_s}}) {
            doc->setEnding(name);
            QVERIFY(idle(pad));
            QCOMPARE(doc->ending(), name);
            QCOMPARE(doc->text().all(), text);
            QCOMPARE(doc->cursor(), text.size());
        }
        for (int i = 0; i < 3; ++i)
            doc->undo();
        QCOMPARE(doc->text().all(), u"a\r\nb\nc\rd"_s);
        QCOMPARE(doc->ending(), u"mixed"_s);
        QVERIFY(!doc->modified());
    }

    void search()
    {
        const Text text(u"One one\r\nstone ONE\nolá \xDCFF one\n\n1999-12-31 and 2027-01-02"_s);
        const auto all = [&](const Search &search) {
            QList<qint64> found;
            search.in(text, 0, nullptr, [&](qint64 at, qint64, const QRegularExpressionMatch *) {
                found << at;
                return true;
            });
            return found;
        };
        QCOMPARE(all({u"one"_s, false, false, false}), (QList<qint64>{0, 4, 11, 15, 25}));
        QCOMPARE(all({u"one"_s, true, false, false}), (QList<qint64>{4, 11, 25}));
        QCOMPARE(all({u"one"_s, false, true, false}), (QList<qint64>{0, 4, 15, 25}));
        QCOMPARE(all({u"^o"_s, false, false, true}), (QList<qint64>{0, 19}));
        QCOMPARE(all({u"e$"_s, true, false, true}), (QList<qint64>{6, 27}));
        QVERIFY(all({u"x*"_s, true, false, true}).isEmpty());
        QVERIFY(!Search(u"("_s, true, false, true).valid());
        qint64 count = 0;
        QCOMPARE(Search(u"(\\d+)-(\\d+)-(\\d+)"_s, true, false, true).replaceAll(text, u"\\3/\\2/\\1\\n"_s, u"\r\n"_s, nullptr, &count).mid(30), u"31/12/1999\r\n and 02/01/2027\r\n"_s);
        QCOMPARE(count, 2);
        const Text long_(u"ab"_s.repeated(300'000) + u"\nab"_s); // across the pieces
        QCOMPARE(Search(u"BA"_s, false, false, false).replaceAll(long_, u"-"_s, u"\n"_s, nullptr, &count).size(), 300'004);
        QCOMPARE(count, 299'999);
        QVERIFY(Search(u"ab"_s, false, false, false).replaceAll(long_, u"ab"_s, u"\n"_s, nullptr, &count) == long_);
    }

    void findInTheTab()
    {
        const QString dir = fresh();
        Notepad pad(dir);
        pad.start({});
        Document *doc = pad.document();
        doc->insertWhole(u"cat dog cat bird cat"_s);
        doc->setCursor(5);
        doc->look(u"cat"_s, false, false, false, true);
        QTRY_COMPARE(doc->match(), 2);
        QCOMPARE(doc->matches(), 3);
        doc->step(1);
        QCOMPARE(doc->match(), 3);
        doc->step(1);
        QCOMPARE(doc->match(), 1); // around
        doc->step(-1);
        QCOMPARE(doc->match(), 3);
        doc->step(1);
        doc->replaceOne(u"cow"_s);
        QTRY_COMPARE(doc->matches(), 2);
        QCOMPARE(doc->text().all(), u"cow dog cat bird cat"_s);
        QTRY_COMPARE(doc->match(), 1);
        QSignalSpy replaced(doc, &Document::replaced);
        doc->replaceAll(u"\\0"_s); // only an expression reads this
        QTRY_COMPARE(replaced.size(), 1);
        QCOMPARE(doc->text().all(), u"cow dog \\0 bird \\0"_s);
        doc->undo();
        QCOMPARE(doc->text().all(), u"cow dog cat bird cat"_s);
        // more than are remembered
        doc->insertWhole(u"a b\n"_s.repeated(150'000));
        doc->look(u"a"_s, true, false, false, true);
        QTRY_VERIFY(!doc->searching());
        QCOMPARE(doc->matches(), 150'000);
        doc->setCursor(500'000);
        doc->step(1);
        QTRY_COMPARE(doc->selected(), 1);
        QCOMPARE(doc->selectionStart(), 500'000);
        doc->step(1);
        QTRY_COMPARE(doc->selectionStart(), 500'004);
        doc->step(-1);
        QTRY_COMPARE(doc->selectionStart(), 500'000);
        doc->setCursor(0);
        doc->step(-1);
        QTRY_COMPARE(doc->selectionStart(), 599'996);
    }

    // ---- the window

    void keyboard()
    {
        Notepad pad(fresh());
        pad.start({});
        QQuickWindow window;
        window.resize(600, 400);
        Editor editor(window.contentItem());
        editor.setSize({600, 400});
        editor.setDocument(pad.document());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        editor.forceActiveFocus();
        Document *doc = pad.document();
        const auto text = [&] { return doc->text().all(); };
        const auto type = [&](const QString &s) {
            for (const QChar c : s)
                c == u'\n' ? QTest::keyClick(&window, Qt::Key_Return) : c == u'\t' ? QTest::keyClick(&window, Qt::Key_Tab) : QTest::sendKeyEvent(QTest::Click, &window, Qt::Key_unknown, QString(c), Qt::NoModifier);
        };
        type(u"\tone two\nthree"_s);
        QCOMPARE(text(), u"\tone two\n\tthree"_s); // as far in as the line above
        QTest::keyClick(&window, Qt::Key_Up);
        QCOMPARE(doc->cursor(), 6);
        QTest::keyClick(&window, Qt::Key_Home);
        QCOMPARE(doc->cursor(), 1);
        QTest::keyClick(&window, Qt::Key_Home);
        QCOMPARE(doc->cursor(), 0);
        QTest::keyClick(&window, Qt::Key_Right, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_Right, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(doc->selected(), 4);
        QTest::keyClick(&window, Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(text(), u"\ttwo\n\tthree"_s);
        QTest::keyClick(&window, Qt::Key_End, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(text(), u"\ttwo\n\tthreeone "_s);
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_Tab, Qt::ShiftModifier);
        QCOMPARE(text(), u"two\nthreeone "_s);
        QTest::keyClick(&window, Qt::Key_Tab);
        QCOMPARE(text(), u"\ttwo\n\tthreeone "_s);
        QTest::keyClick(&window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(text(), u"two\nthreeone "_s);
        QTest::keyClick(&window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(text(), u"\ttwo\n\tthreeone "_s);
        QTest::keyClick(&window, Qt::Key_Home, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_D, Qt::ControlModifier);
        QCOMPARE(text(), u"\tthreeone "_s);
        QTest::keyClick(&window, Qt::Key_End);
        QTest::keyClick(&window, Qt::Key_Backspace, Qt::ControlModifier);
        QCOMPARE(text(), u"\t"_s);
        // letters in two halves and with marks are one step
        doc->edit(0, 1, u"🌊e\u0301x"_s);
        QTest::keyClick(&window, Qt::Key_Left);
        QTest::keyClick(&window, Qt::Key_Left);
        QCOMPARE(doc->cursor(), 2);
        QTest::keyClick(&window, Qt::Key_Backspace);
        QCOMPARE(text(), u"e\u0301x"_s);
        // a composed letter
        QInputMethodEvent composing(u"~"_s, {});
        QCoreApplication::sendEvent(&editor, &composing);
        QCOMPARE(text(), u"e\u0301x"_s);
        QInputMethodEvent commit;
        commit.setCommitString(u"ã"_s);
        QCoreApplication::sendEvent(&editor, &commit);
        QCOMPARE(text(), u"ãe\u0301x"_s);
        // line endings of the file for what is typed and pasted; CR LF is one step
        doc->insertWhole(u"a\r\nb"_s);
        doc->setCursor(1);
        type(u"\n"_s);
        QCOMPARE(text(), u"a\r\n\r\nb"_s);
        QTest::keyClick(&window, Qt::Key_Backspace);
        QCOMPARE(text(), u"a\r\nb"_s);
        QTest::keyClick(&window, Qt::Key_Right);
        QCOMPARE(doc->cursor(), 3);
        QGuiApplication::clipboard()->setText(u"1\n2\r3\r\n"_s);
        QTest::keyClick(&window, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(text(), u"a\r\n1\r\n2\r\n3\r\nb"_s);
        // a strange byte is copied as it is
        doc->insertWhole(u"x"_s + QChar(0xDCFF));
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(&window, Qt::Key_End);
        QTest::keyClick(&window, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(text(), (u"x"_s + QChar(0xDCFF)).repeated(2));
    }

    void mouse()
    {
        Notepad pad(fresh());
        pad.start({});
        QQuickWindow window;
        window.resize(600, 400);
        Editor editor(window.contentItem());
        editor.setSize({600, 400});
        editor.setDocument(pad.document());
        Document *doc = pad.document();
        doc->insertWhole(u"one two three\nfour five\n"_s + u"many words on a line that is wrapped "_s.repeated(20) + u'\n' + u"line\n"_s.repeated(300));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const auto at = [&](qint64 pos) {
            doc->show(pos);
            QTest::qWait(30);
            return editor.boxOf(pos).center().toPoint();
        };
        const QPoint two = at(5);
        QCOMPARE(editor.positionAt(two), 5);
        for (const qint64 pos : {0, 3, 13, 14, 23, 200, 400, 700}) {
            const QRectF box = editor.boxOf(at(pos).isNull() ? 0 : pos);
            QVERIFY2(!box.isEmpty(), qPrintable(QString::number(pos)));
            QCOMPARE(editor.positionAt(box.center()), pos);
        }
        doc->show(0);
        QTest::qWait(30);
        QTest::mouseClick(&window, Qt::LeftButton, {}, two);
        QCOMPARE(doc->cursor(), 5);
        QTest::mouseDClick(&window, Qt::LeftButton, {}, two);
        QCOMPARE(doc->selectionStart(), 4);
        QCOMPARE(doc->selectionEnd(), 7);
        QTest::qWait(700);
        QTest::mousePress(&window, Qt::LeftButton, {}, two);
        QTest::mouseMove(&window, two + QPoint(5, 20));
        QTest::mouseMove(&window, two + QPoint(5, 22));
        QTest::mouseRelease(&window, Qt::LeftButton, {}, two + QPoint(5, 22));
        QCOMPARE(doc->selectionStart(), 5);
        QVERIFY(doc->selectionEnd() > 14 && doc->selectionEnd() < 23);
        // to the end by the bar, by the wheel and back
        editor.scrollTo(1);
        QTRY_COMPARE(editor.position(), 1.0);
        QVERIFY(!editor.boxOf(doc->text().size()).isEmpty());
        editor.scrollTo(0);
        QTRY_COMPARE(editor.position(), 0.0);
        QCOMPARE(doc->top, 0);
        for (int i = 0; i < 2000 && editor.position() < 1; ++i) { // it goes down all the time, without a jump
            const qreal was = editor.position();
            editor.scrollBy(37);
            QCoreApplication::processEvents();
            QVERIFY(editor.position() >= was);
        }
        QCOMPARE(editor.position(), 1.0);
        for (int i = 0; i < 2000 && editor.position() > 0; ++i) {
            const qreal was = editor.position();
            editor.scrollBy(-37);
            QCoreApplication::processEvents();
            QVERIFY(editor.position() <= was);
        }
        QCOMPARE(doc->top, 0);
    }

    void colors()
    {
        const Text text(u"int main() { return 0; } // done\n/* a\nb */ int x;\n"_s);
        Colors colors;
        const auto language = Colors::languageOf(u"/a/b.cpp"_s, {}, text);
        QVERIFY(language.isValid());
        colors.setDark(true);
        colors.setLanguage(language);
        QVERIFY(colors.reach(text, 3, 1000));
        QVERIFY(!colors.line(text.mid(0, 32), 0).isEmpty());
        const auto second = colors.line(text.mid(37, 13), 2); // the comment goes on from the line before
        QVERIFY(!second.isEmpty() && second[0].start == 0 && second[0].length >= 4);
        QVERIFY(!Colors::languageOf(u"/a/b.txt"_s, {}, text).isValid());
        QCOMPARE(Colors::languageOf(u"/a/run"_s, {}, Text(u"#!/bin/bash\necho\n"_s)).name(), u"Bash"_s);
    }

    void accessible()
    {
        installAccess();
        Notepad pad(fresh());
        pad.start({});
        QQuickWindow window;
        Editor editor(window.contentItem());
        editor.setSize({600, 400});
        editor.setDocument(pad.document());
        pad.document()->insertWhole(u"hello world"_s);
        QAccessibleInterface *access = QAccessible::queryAccessibleInterface(&editor);
        QVERIFY(access && access->role() == QAccessible::EditableText && access->textInterface() && access->editableTextInterface());
        QCOMPARE(access->textInterface()->text(0, 5), u"hello"_s);
        access->textInterface()->setSelection(0, 0, 5);
        QCOMPARE(pad.document()->selected(), 5);
        access->editableTextInterface()->replaceText(0, 5, u"good"_s);
        QCOMPARE(pad.document()->text().all(), u"good world"_s);
    }

    void binary()
    {
        const QString dir = fresh(), path = dir + "/a.bin"_L1;
        QByteArray bytes;
        QRandomGenerator random(9);
        for (int i = 0; i < 300'000; ++i)
            bytes += char(random.bounded(256));
        QVERIFY(put(path, bytes));
        Notepad pad(dir + "/vault"_L1);
        pad.start({path});
        QVERIFY(idle(pad));
        Document *doc = pad.document();
        QCOMPARE(doc->notice(), u"binary"_s);
        doc->edit(0, 0, u"x"_s); // not by mistake
        QVERIFY(!doc->modified());
        QQuickWindow window; // and it can be drawn
        window.resize(600, 400);
        Editor editor(window.contentItem());
        editor.setSize({600, 400});
        editor.setDocument(doc);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        for (int i = 0; i < 10; ++i) {
            editor.scrollTo(i / 9.0);
            QVERIFY(!window.grabWindow().isNull());
        }
        doc->unlock();
        doc->edit(5, 0, u"x"_s);
        QSignalSpy saved(doc, &Document::saved);
        doc->save(path);
        QTRY_COMPARE(saved.size(), 1);
        QVERIFY(bytesOf(path) == bytes.first(5) + 'x' + bytes.sliced(5) || doc->text().mid(0, 5).toUtf8().size() != 5);
    }

    void big_data()
    {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<int>("times");
        QTest::newRow("120 MB in 2 million lines") << QByteArray("The quick brown fox jumps over the lazy dog, and ol\xC3\xA1 mundo\n") << 2'000'000;
        QTest::newRow("one line of 100 MB") << QByteArray("abcde fgh ") << 10'000'000;
    }
    void big() // the window goes on while it is opened, edited, searched and saved
    {
        QFETCH(QByteArray, line);
        QFETCH(int, times);
        const QString dir = fresh(), path = dir + "/big"_L1;
        QVERIFY(put(path, line.repeated(times)));
        QQuickWindow window;
        window.resize(900, 600);
        Editor editor(window.contentItem());
        editor.setSize({900, 600});
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        Notepad pad(dir + "/vault"_L1);
        qint64 gap = 0;
        QElapsedTimer clock;
        QTimer tick;
        connect(&tick, &QTimer::timeout, this, [&] { gap = qMax(gap, clock.restart()); });
        clock.start();
        tick.start(1);
        const auto worst = [&](const char *what) {
            QTest::qWait(60);
            qInfo("%s: the longest pause was %lld ms", what, gap);
            return std::exchange(gap, 0);
        };
        QElapsedTimer all;
        all.start();
        pad.start({path});
        Document *doc = pad.document();
        editor.setDocument(doc);
        QVERIFY(idle(pad));
        qInfo("read in %lld ms", all.elapsed());
        const qint64 limit = 250; // a slow computer that runs other tests too; alone it is far less
        QVERIFY(worst("open") < limit);
        QCOMPARE(doc->text().size(), qint64(QString::fromUtf8(line).size()) * times);
        for (const qreal to : {0.5, 1.0, 0.3}) {
            editor.scrollTo(to);
            QTest::qWait(20);
        }
        QVERIFY(worst("scroll") < limit);
        doc->show(doc->text().size() / 2);
        editor.forceActiveFocus();
        for (int i = 0; i < 30; ++i) {
            QTest::keyClick(&window, Qt::Key_X);
            QTest::qWait(5);
        }
        QVERIFY(worst("type") < limit);
        doc->look(u"mundo"_s, false, false, false, true);
        QTRY_VERIFY(!doc->searching());
        QVERIFY(worst("find") < limit);
        QSignalSpy saved(doc, &Document::saved);
        doc->save(path);
        QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30'000);
        QVERIFY(worst("save") < limit);
        QCOMPARE(QFileInfo(path).size(), qint64(line.size()) * times + 30);
        doc->undo();
        QTest::qWait(1500); // it is kept meanwhile
        QVERIFY(worst("keep") < limit);
        editor.setDocument(nullptr);
    }
};

int main(int argc, char *argv[])
{
    if (argc > 3 && !qstrcmp(argv[1], "--child"))
        return child(argc, argv);
    QTemporaryDir home; // nothing of the person who runs this is read or written
    for (const char *name : {"XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME"})
        qputenv(name, home.path().toUtf8());
    QGuiApplication app(argc, argv);
    app.setOrganizationName(u"vitro-notepad-test"_s);
    app.setApplicationName(u"vitro-notepad-test"_s);
    TestNotepad test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_notepad.moc"
