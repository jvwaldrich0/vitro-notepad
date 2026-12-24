// SPDX-License-Identifier: GPL-3.0-or-later
#include "document.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>
#include <QUuid>

using namespace Qt::StringLiterals;

static constexpr qsizetype MostFound = 100'000;
static constexpr qint64 MostUndo = 512ll << 20; // bytes

static QString nameOf(Disk::Result result)
{
    static const QStringList names{u"done"_s, u"missing"_s, u"notfile"_s, u"unreadable"_s, u"memory"_s, u"readonly"_s, u"space"_s, u"changed"_s, u"letter"_s, u"failed"_s, u"partial"_s};
    return names.value(result);
}

static QJsonObject toJson(const Disk::Stamp &stamp)
{
    if (!stamp.there())
        return {};
    return {{"device"_L1, QString::number(stamp.device)}, {"inode"_L1, QString::number(stamp.inode)}, {"size"_L1, QString::number(stamp.size)}, {"time"_L1, QString::number(stamp.time)}};
}

static Disk::Stamp stampFrom(const QJsonObject &o)
{
    if (o.isEmpty())
        return {};
    return {o["device"_L1].toString().toULongLong(), o["inode"_L1].toString().toULongLong(), o["size"_L1].toString().toLongLong(), o["time"_L1].toString().toLongLong()};
}

template<typename Work, typename Done>
void Document::later(Work work, Done done)
{
    QThreadPool::globalInstance()->start([guard = QPointer(this), work = std::move(work), done = std::move(done)]() mutable {
        auto result = work();
        QMetaObject::invokeMethod(qApp, [guard = std::move(guard), result = std::move(result), done = std::move(done)]() mutable {
            if (guard)
                done(result);
        }, Qt::QueuedConnection);
    });
}

Document::Document(Vault *vault, QObject *parent)
    : QObject(parent)
    , m_vault(vault)
    , m_id(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    m_keeping.setSingleShot(true);
    connect(&m_keeping, &QTimer::timeout, this, &Document::keep);
    m_recount.setSingleShot(true);
    m_recount.setInterval(120);
    connect(&m_recount, &QTimer::timeout, this, &Document::count);
}

Document::~Document()
{
    if (m_stop)
        *m_stop = true;
}

qint64 Document::Step::weight() const
{
    qint64 n = 64 + (before ? before->size() * 2 : 0);
    for (const Edit &edit : edits)
        n += 64 + (edit.out.size() + edit.in.size()) * 2;
    return n;
}

QString Document::title() const
{
    if (!m_path.isEmpty())
        return QFileInfo(m_path).fileName();
    // a tab without a file is called by its first words
    for (const QString &line : m_text.mid(0, 400).split(u'\n')) {
        const QString words = line.simplified();
        if (!words.isEmpty())
            return words.size() > 40 ? words.first(40).trimmed() + u'…' : words;
    }
    return {};
}

double Document::column() const
{
    const qint64 start = m_text.lineStart(m_text.lineOf(m_cursor)), size = m_cursor - start;
    if (size > 10'000)
        return size + 1;
    qint64 letters = 0;
    for (const QChar c : m_text.mid(start, size))
        letters += !c.isLowSurrogate() || Codec::isStrange(c);
    return letters + 1;
}

void Document::setLanguage(const QString &language)
{
    if (language == m_language)
        return;
    m_language = language;
    Q_EMIT languageChanged();
}

void Document::setNotice(const QString &notice)
{
    if (notice == m_notice)
        return;
    m_notice = notice;
    Q_EMIT noticeChanged();
}

void Document::setBusy(bool busy)
{
    if (busy == m_busy)
        return;
    m_busy = busy;
    Q_EMIT busyChanged();
}

void Document::setPath(const QString &path)
{
    if (path == m_path)
        return;
    m_path = path;
    Q_EMIT titleChanged();
    Q_EMIT languageChanged();
}

// ---- the cursor

void Document::setCursor(qint64 cursor, bool select)
{
    setSelection(select ? m_anchor : cursor, cursor);
}

void Document::setSelection(qint64 anchor, qint64 cursor)
{
    const auto whole = [this](qint64 pos) { // never inside of CR LF or of a letter in two halves
        pos = qBound<qint64>(0, pos, m_text.size());
        const QChar a = m_text.at(pos - 1), b = m_text.at(pos);
        return pos > 0 && pos < m_text.size() && ((a == u'\r' && b == u'\n') || (a.isHighSurrogate() && b.isLowSurrogate())) ? pos - 1 : pos;
    };
    const bool same = anchor == cursor;
    cursor = whole(cursor);
    anchor = same ? cursor : whole(anchor);
    if (cursor == m_cursor && anchor == m_anchor)
        return;
    m_cursor = cursor;
    m_anchor = anchor;
    m_joinable = false;
    Q_EMIT cursorChanged();
    if (m_total)
        Q_EMIT matchesChanged();
}

void Document::show(double at, double size)
{
    setSelection(at, at + size);
    Q_EMIT moved();
}

void Document::goTo(double line)
{
    show(m_text.lineStart(qBound<qint64>(0, line - 1, m_text.lines() - 1)));
}

// ---- editing

void Document::edit(qint64 pos, qint64 size, const QString &with, Kind kind)
{
    if (blocked() || (!size && with.isEmpty()))
        return;
    pos = qBound<qint64>(0, pos, m_text.size());
    size = qBound<qint64>(0, size, m_text.size() - pos);
    Edit edit{pos, m_text.mid(pos, size), with};
    const qint64 cursor = pos + with.size();

    if (m_joinable && kind != Other && m_step && m_step == qsizetype(m_steps.size()) && state() != m_savedState) {
        Step &last = m_steps.back();
        Edit &before = last.edits.last();
        bool joined = false;
        if (last.kind == kind && last.edits.size() == 1) {
            if (kind == Typing && !size && !before.in.isEmpty() && before.at + before.in.size() == pos && !(before.in.back().isSpace() && !with.front().isSpace())) { // word by word
                before.in += with;
                joined = true;
            } else if (kind == Erasing && with.isEmpty() && before.in.isEmpty() && before.at == pos + size) {
                before.at = pos;
                before.out.prepend(edit.out);
                joined = true;
            } else if (kind == Erasing && with.isEmpty() && before.in.isEmpty() && before.at == pos) {
                before.out += edit.out;
                joined = true;
            }
        }
        if (joined) {
            m_weight += edit.out.size() * 2 + with.size() * 2;
            last.cursorAfter = last.anchorAfter = cursor;
            last.state = ++m_states;
            m_text.replace(pos, size, with);
            m_cursor = m_anchor = cursor;
            Q_EMIT edited(pos, size, with.size());
            change();
            Q_EMIT moved();
            return;
        }
    }

    Step step;
    step.kind = kind;
    step.cursorBefore = m_cursor;
    step.anchorBefore = m_anchor;
    step.cursorAfter = step.anchorAfter = cursor;
    step.edits << std::move(edit);
    push(std::move(step));
    m_joinable = true;
}

void Document::push(Step &&step)
{
    while (qsizetype(m_steps.size()) > m_step) {
        m_weight -= m_steps.back().weight();
        m_steps.pop_back();
    }
    step.state = ++m_states;
    step.shapeBefore = shape();
    if (!step.after)
        step.shapeAfter = step.shapeBefore;
    m_weight += step.weight();
    m_steps.push_back(std::move(step));
    ++m_step;
    while (m_weight > MostUndo && m_steps.size() > 1) { // the oldest ones go
        m_weight -= m_steps.front().weight();
        m_base = m_steps.front().state;
        m_steps.erase(m_steps.begin());
        --m_step;
    }
    apply(m_steps.back(), false);
}

void Document::apply(const Step &step, bool back)
{
    m_joinable = false;
    if (step.before) {
        const qint64 was = m_text.size();
        m_text = back ? *step.before : *step.after;
        setShape(back ? step.shapeBefore : step.shapeAfter);
        m_cursor = back ? step.cursorBefore : step.cursorAfter;
        m_anchor = back ? step.anchorBefore : step.anchorAfter;
        Q_EMIT edited(0, was, m_text.size());
    } else {
        const auto one = [&](qint64 at, const QString &out, const QString &in) {
            m_text.replace(at, out.size(), in);
            Q_EMIT edited(at, out.size(), in.size());
        };
        m_cursor = back ? step.cursorBefore : step.cursorAfter; // the view asks for it while it is told of the edits
        m_anchor = back ? step.anchorBefore : step.anchorAfter;
        if (back)
            for (auto it = step.edits.crbegin(); it != step.edits.crend(); ++it)
                one(it->at, it->in, it->out);
        else
            for (const Edit &edit : step.edits)
                one(edit.at, edit.out, edit.in);
    }
    change();
    Q_EMIT moved();
}

void Document::undo()
{
    if (!canUndo() || blocked())
        return;
    const Step step = m_steps[--m_step];
    apply(step, true);
}

void Document::redo()
{
    if (!canRedo() || blocked())
        return;
    const Step step = m_steps[m_step++];
    apply(step, false);
}

void Document::swap(const Text &text, const Shape &shape, qint64 cursor)
{
    Step step;
    step.before = m_text;
    step.after = text;
    step.shapeAfter = shape;
    step.cursorBefore = m_cursor;
    step.anchorBefore = m_anchor;
    step.cursorAfter = step.anchorAfter = qMin(cursor, text.size());
    push(std::move(step));
}

void Document::setShape(const Shape &shape)
{
    const bool format = !(m_format == shape.format), ending = m_ending != shape.ending;
    m_format = shape.format;
    m_ending = shape.ending;
    m_newline = shape.newline;
    if (format)
        Q_EMIT formatChanged();
    if (ending)
        Q_EMIT endingChanged();
}

void Document::setText(const Text &text, const Shape &shape)
{
    const qint64 was = m_text.size();
    m_text = text;
    m_steps.clear();
    m_step = 0;
    m_weight = 0;
    m_base = ++m_states;
    m_cursor = m_anchor = 0;
    setShape(shape);
    Q_EMIT edited(0, was, m_text.size());
    Q_EMIT cursorChanged();
}

void Document::change()
{
    ++m_revision;
    judge();
    keepSoon();
    Q_EMIT cursorChanged();
    if (m_path.isEmpty())
        Q_EMIT titleChanged();
    if (m_search.valid()) {
        m_searching = true;
        m_found.clear();
        m_recount.start();
        Q_EMIT matchesChanged();
    }
}

void Document::judge()
{
    const bool modified = m_path.isEmpty() ? m_text.size() > 0 : state() != m_savedState || !(m_format == m_savedFormat);
    if (modified == m_modified)
        return;
    m_modified = modified;
    Q_EMIT modifiedChanged();
}

void Document::findEnding(const Text &text, Shape *shape)
{
    qint64 feeds = 0, returns = 0, both = 0;
    for (qsizetype i = 0; i < text.pieces(); ++i) {
        const QStringView s = text.piece(i);
        const char16_t *p = s.utf16();
        qint64 r = 0;
        for (qsizetype k = 0; k < s.size(); ++k) {
            feeds += p[k] == u'\n';
            r += p[k] == u'\r';
        }
        returns += r;
        if (r)
            for (qsizetype k = 0; k + 1 < s.size(); ++k)
                both += p[k] == u'\r' && p[k + 1] == u'\n';
    }
    feeds -= both;
    returns -= both;
    const qint64 most = qMax(feeds, qMax(returns, both));
    if (!most)
        return;
    shape->newline = most == feeds ? u"\n"_s : most == both ? u"\r\n"_s : u"\r"_s;
    shape->ending = most != feeds + returns + both ? u"mixed"_s : most == feeds ? u"LF"_s : most == both ? u"CRLF"_s : u"CR"_s;
}

void Document::setEnding(const QString &ending)
{
    if (blocked() || ending == m_ending)
        return;
    Shape shape{m_format, ending, ending == "CRLF"_L1 ? u"\r\n"_s : ending == "CR"_L1 ? u"\r"_s : u"\n"_s};
    if (m_text.lines() == 1) {
        setShape(shape);
        return;
    }
    setBusy(true);
    struct Made {
        Text text;
        qint64 cursor;
    };
    later([text = m_text, newline = shape.newline, cursor = m_cursor] {
        Made made;
        made.cursor = cursor;
        for (qsizetype i = 0; i < text.pieces(); ++i) {
            const QStringView s = text.piece(i);
            QString part;
            part.reserve(s.size() + s.size() / 16);
            for (qsizetype k = 0; k < s.size(); ++k) {
                if (s[k] != u'\n' && s[k] != u'\r') {
                    part += s[k];
                    continue;
                }
                const qsizetype size = s[k] == u'\r' && k + 1 < s.size() && s[k + 1] == u'\n' ? 2 : 1; // never in two pieces
                if (text.startOf(i) + k < cursor)
                    made.cursor += newline.size() - size;
                part += newline;
                k += size - 1;
            }
            made.text.append(part);
        }
        return made;
    }, [this, shape](const Made &made) {
        setBusy(false);
        swap(made.text, shape, made.cursor);
    });
}

void Document::setFormat(const QString &codec, bool bom)
{
    const Format format{codec, bom && codec.startsWith("UTF-"_L1)};
    if (m_busy || format == m_format)
        return;
    m_format = format;
    ++m_revision;
    Q_EMIT formatChanged();
    judge();
    keepSoon();
}

QString Document::letter(double at) const
{
    const QString s = m_text.mid(at, m_text.at(at).isHighSurrogate() ? 2 : 1);
    if (s.isEmpty())
        return s;
    const char32_t c = s.size() == 2 ? QChar::surrogateToUcs4(s[0], s[1]) : s[0].unicode();
    const QString code = u"U+%1"_s.arg(uint(c), 4, 16, u'0').toUpper();
    return QChar::isPrint(c) && !QChar::isSurrogate(c) ? u"%1 (%2)"_s.arg(s, code) : code;
}

// ---- files

void Document::load(const QString &path, const QString &codec, qint64 line)
{
    setPath(path);
    setBusy(true);
    struct Got {
        Disk::Loaded file;
        Shape shape;
    };
    later([path, codec] {
        Got got{Disk::load(path, codec), {}};
        got.shape.format = got.file.read.format;
        findEnding(got.file.read.text, &got.shape);
        return got;
    }, [this, line](const Got &got) {
        setBusy(false);
        if (got.file.result == Disk::Missing && QFileInfo(QFileInfo(m_path).path()).isDir()) { // made when it is saved
            setNotice(u"new"_s);
            m_savedState = state();
            Q_EMIT loaded();
            return;
        }
        if (got.file.result != Disk::Done) {
            Q_EMIT unopened(nameOf(got.file.result), got.file.why);
            return;
        }
        m_stamp = m_seen = got.file.stamp;
        setText(got.file.read.text, got.shape);
        m_savedFormat = m_format;
        m_savedState = state();
        m_locked = got.file.read.binary;
        setNotice(got.file.read.binary ? u"binary"_s : got.file.read.strange ? u"strange"_s : QString());
        judge();
        Q_EMIT busyChanged();
        Q_EMIT loaded();
        if (line > 0)
            goTo(line);
    });
}

void Document::reload(const QString &codec)
{
    if (m_busy || m_saving || m_path.isEmpty())
        return;
    setBusy(true);
    struct Got {
        Disk::Loaded file;
        Shape shape;
    };
    later([path = m_path, codec] {
        Got got{Disk::load(path, codec), {}};
        got.shape.format = got.file.read.format;
        findEnding(got.file.read.text, &got.shape);
        return got;
    }, [this](const Got &got) {
        setBusy(false);
        if (got.file.result != Disk::Done) {
            Q_EMIT failed(got.file.result == Disk::BadLetter ? u"misfit"_s : nameOf(got.file.result), got.file.why, -1);
            return;
        }
        m_stamp = m_seen = got.file.stamp;
        m_savedFormat = got.shape.format;
        m_locked = false;
        if (!(got.file.read.text == m_text) || !(got.shape.format == m_format)) {
            const Text &text = got.file.read.text;
            swap(text, got.shape, text.lineStart(qMin(m_text.lineOf(m_cursor), text.lines() - 1)));
        }
        m_savedState = state();
        m_locked = got.file.read.binary;
        setNotice(got.file.read.binary ? u"binary"_s : got.file.read.strange ? u"strange"_s : QString());
        judge();
        keepSoon();
        Q_EMIT busyChanged();
        Q_EMIT loaded();
    });
}

void Document::save(const QString &path, bool force)
{
    if (m_busy || m_saving || path.isEmpty())
        return;
    m_saving = true;
    m_joinable = false;
    Q_EMIT busyChanged();
    const bool other = path != m_path;
    later([=, this, vault = m_vault, id = m_id, revision = ++m_revision, about = about(), text = m_text, format = m_format, expected = other ? Disk::Stamp() : m_stamp] {
        return Disk::save(path, text, format, expected, force, [&] { return vault->write(id, revision, about, text); });
    }, [this, path, format = m_format, state = state()](const Disk::Saved &saved) {
        m_saving = false;
        Q_EMIT busyChanged();
        if (saved.result != Disk::Done) {
            if (saved.result == Disk::Partial) // the file is neither the old nor the new one
                m_savedState = -1;
            judge();
            keepSoon();
            Q_EMIT failed(nameOf(saved.result), saved.why, saved.bad);
            return;
        }
        m_stamp = m_seen = saved.stamp;
        m_savedFormat = format;
        m_savedState = state;
        setPath(path);
        setNotice({});
        judge();
        keepSoon();
        Q_EMIT this->saved(path);
    });
}

void Document::keepMine()
{
    m_stamp = m_seen = Disk::stamp(m_path);
    m_savedState = -1;
    ++m_revision;
    setNotice({});
    judge();
    keepSoon();
}

void Document::unlock()
{
    m_locked = false;
    setNotice({});
    Q_EMIT busyChanged();
}

void Document::dismissNotice()
{
    setNotice({});
}

void Document::check()
{
    if (m_path.isEmpty() || m_busy || m_saving)
        return;
    const Disk::Stamp now = Disk::stamp(m_path);
    if (now == m_seen)
        return;
    m_seen = now;
    if (now == m_stamp) {
        if (m_notice == "changed"_L1)
            setNotice({});
        return;
    }
    if (now.there()) {
        setNotice(u"changed"_s);
        return;
    }
    setNotice(u"gone"_s); // this is the only copy now
    m_savedState = -1;
    ++m_revision;
    judge();
    keepSoon();
}

// ---- the vault

QJsonObject Document::about() const
{
    return {{"path"_L1, m_path}, {"codec"_L1, m_format.codec}, {"bom"_L1, m_format.bom}, {"savedCodec"_L1, m_savedFormat.codec}, {"savedBom"_L1, m_savedFormat.bom},
            {"ending"_L1, m_ending}, {"newline"_L1, m_newline}, {"language"_L1, m_language}, {"cursor"_L1, double(m_cursor)}, {"order"_L1, m_order}, {"stamp"_L1, toJson(m_stamp)}};
}

void Document::keepSoon()
{
    // a long text isn't written all the time
    if (!m_keeping.isActive())
        m_keeping.start(int(qBound(qint64(500), m_cost * 10, qint64(30000))));
}

void Document::keep()
{
    if (m_keepingNow || m_busy) {
        keepSoon();
        return;
    }
    m_keepingNow = true;
    struct Wrote {
        bool good = true;
        QString why;
        qint64 ms = 0;
    };
    later([vault = m_vault, id = m_id, revision = m_revision, wanted = m_modified, about = about(), text = m_text] {
        QElapsedTimer timer;
        timer.start();
        Wrote wrote;
        if (wanted)
            wrote.good = vault->write(id, revision, about, text, &wrote.why);
        else
            vault->drop(id, revision);
        wrote.ms = timer.elapsed();
        return wrote;
    }, [this, revision = m_revision, wanted = m_modified](const Wrote &wrote) {
        m_keepingNow = false;
        m_cost = wrote.ms;
        if (!wrote.good) {
            m_cost = 1000; // again in ten seconds
            keepSoon();
            if (!std::exchange(m_keepFailed, true))
                Q_EMIT notKept(wrote.why);
            return;
        }
        if (wanted) {
            m_keepFailed = false;
            Q_EMIT kept();
        }
        if (revision != m_revision || wanted != m_modified)
            keepSoon();
    });
}

bool Document::keepNow(QString *why)
{
    if (m_busy) // what is being read is where it was
        return true;
    if (m_modified)
        return m_vault->write(m_id, m_revision, about(), m_text, why);
    m_vault->drop(m_id, m_revision);
    return true;
}

void Document::forget()
{
    m_keeping.stop();
    m_vault->drop(m_id, ++m_revision);
}

void Document::insertWhole(const QString &text)
{
    Shape shape;
    const Text all(text);
    findEnding(all, &shape);
    setText(all, shape);
    m_cursor = m_anchor = all.size();
    change();
}

void Document::restore(const Vault::Kept &kept)
{
    m_id = kept.id;
    const QJsonObject &o = kept.about;
    const Shape shape{{o["codec"_L1].toString(u"UTF-8"_s), o["bom"_L1].toBool()}, o["ending"_L1].toString(u"LF"_s), o["newline"_L1].toString(u"\n"_s)};
    m_savedFormat = {o["savedCodec"_L1].toString(u"UTF-8"_s), o["savedBom"_L1].toBool()};
    m_stamp = stampFrom(o["stamp"_L1].toObject());
    m_order = o["order"_L1].toInt();
    setPath(o["path"_L1].toString());
    setLanguage(o["language"_L1].toString());
    m_savedState = -1;
    setBusy(true);
    struct Got {
        bool good = false, same = false;
        Text text;
        Disk::Stamp stamp;
    };
    later([vault = m_vault, id = m_id, path = m_path, format = shape.format] {
        Got got;
        got.good = vault->read(id, &got.text);
        if (got.good && !path.isEmpty()) {
            got.stamp = Disk::stamp(path);
            if (got.stamp.there() && got.stamp.size <= got.text.size() * 4 + 4) { // it may have been saved just before the end
                const Disk::Loaded file = Disk::load(path, format.codec);
                got.same = file.result == Disk::Done && file.read.format == format && file.read.text == got.text;
                if (got.same)
                    got.stamp = file.stamp;
            }
        }
        return got;
    }, [this, shape, cursor = qint64(o["cursor"_L1].toDouble())](const Got &got) {
        setBusy(false);
        if (!got.good) {
            m_vault->setAside(m_id);
            Q_EMIT unopened(u"kept"_s, {});
            return;
        }
        setText(got.text, shape);
        if (got.same) {
            m_stamp = got.stamp;
            m_savedFormat = m_format;
            m_savedState = state();
        } else if (!m_path.isEmpty() && !(got.stamp == m_stamp)) {
            setNotice(got.stamp.there() ? u"changed"_s : u"gone"_s);
        }
        m_seen = got.stamp;
        ++m_revision;
        judge();
        if (!m_modified)
            keepSoon();
        setCursor(cursor);
        if (m_path.isEmpty())
            Q_EMIT titleChanged();
        Q_EMIT loaded();
        Q_EMIT moved();
    });
}

// ---- search

void Document::look(const QString &what, bool cased, bool words, bool expression, bool jump)
{
    const Search search(what, cased, words, expression);
    if (search == m_search)
        return;
    m_search = search;
    m_jump = jump;
    m_pending = 0;
    m_found.clear();
    m_total = 0;
    Q_EMIT searchChanged();
    m_searching = search.valid();
    if (!m_searching && m_stop)
        *m_stop = true;
    if (m_searching)
        count();
    Q_EMIT matchesChanged();
}

void Document::count()
{
    if (m_stop)
        *m_stop = true;
    if (!m_search.valid())
        return;
    m_recount.stop();
    m_stop = std::make_shared<std::atomic_bool>(false);
    struct Counted {
        QList<std::pair<qint64, qint64>> found;
        qint64 total = 0;
        bool whole = false;
    };
    later([text = m_text, search = m_search, stop = m_stop] {
        Counted counted;
        counted.whole = search.in(text, 0, stop.get(), [&](qint64 at, qint64 size, const QRegularExpressionMatch *) {
            if (counted.total++ < MostFound)
                counted.found.append({at, size});
            return true;
        });
        return counted;
    }, [this, stop = m_stop, revision = m_revision](const Counted &counted) {
        if (!counted.whole || stop != m_stop || m_recount.isActive())
            return;
        m_found = counted.found;
        m_total = counted.total;
        m_searching = false;
        if (std::exchange(m_jump, false) && m_total) {
            const auto it = std::ranges::lower_bound(m_found, selectionStart(), {}, &std::pair<qint64, qint64>::first);
            const auto &[at, size] = it != m_found.end() ? *it : m_found.first();
            pick(at, size);
        }
        Q_EMIT matchesChanged();
        if (const int by = std::exchange(m_pending, 0))
            step(by);
    });
}

void Document::pick(qint64 at, qint64 size)
{
    setSelection(at, at + size);
    Q_EMIT moved();
    Q_EMIT matchesChanged();
}

double Document::match() const
{
    if (m_total > m_found.size())
        return 0;
    const auto it = std::ranges::lower_bound(m_found, selectionStart(), {}, &std::pair<qint64, qint64>::first);
    return it != m_found.end() && it->first == selectionStart() && it->second == selectionEnd() - selectionStart() ? it - m_found.begin() + 1 : 0;
}

void Document::step(int by)
{
    if (m_searching) {
        m_pending = by;
        return;
    }
    if (!m_total)
        return;
    const qint64 from = by > 0 ? selectionEnd() : selectionStart();
    if (m_total <= m_found.size()) {
        const auto it = std::ranges::lower_bound(m_found, from, {}, &std::pair<qint64, qint64>::first);
        const auto &[at, size] = by > 0 ? (it != m_found.end() ? *it : m_found.first()) : (it != m_found.begin() ? *(it - 1) : m_found.last());
        pick(at, size);
        return;
    }
    // too many to remember: they are close to each other, so look around
    using Pair = std::pair<qint64, qint64>;
    later([text = m_text, search = m_search, from, by] {
        Pair hit{-1, 0};
        const auto next = [&](qint64 start) {
            search.in(text, text.lineStart(text.lineOf(start)), nullptr, [&](qint64 at, qint64 size, const QRegularExpressionMatch *) {
                if (at < start)
                    return true;
                hit = {at, size};
                return false;
            });
        };
        if (by > 0) {
            next(from);
            if (hit.first < 0)
                next(0);
            return hit;
        }
        for (const qint64 before : {from, text.size() + 1}) {
            for (qint64 line = text.lineOf(before); line >= 0 && hit.first < 0; --line) {
                const qint64 start = text.lineStart(line);
                search.in(text.mid(start, text.lineEnd(line) - start), start, [&](qint64 at, qint64 size, const QRegularExpressionMatch *) {
                    if (at < before)
                        hit = {at, size};
                    return at < before;
                });
            }
            if (hit.first >= 0)
                break;
        }
        return hit;
    }, [this, revision = m_revision](const Pair &hit) {
        if (hit.first >= 0 && revision == m_revision)
            pick(hit.first, hit.second);
    });
}

void Document::replaceOne(const QString &with)
{
    if (blocked() || !m_search.valid())
        return;
    bool on = false; // is a match selected?
    const qint64 start = selectionStart(), size = selectionEnd() - start, line = m_text.lineStart(m_text.lineOf(start));
    if (size && !m_searching) {
        const QString s = m_text.mid(line, m_text.lineEnd(m_text.lineOf(start)) - line);
        m_search.in(s, line, [&](qint64 at, qint64 n, const QRegularExpressionMatch *) {
            on = at == start && n == size;
            return at < start;
        });
    }
    if (on)
        edit(start, size, m_search.replacement(m_text, start, size, with, m_newline));
    step(1);
}

void Document::replaceAll(const QString &with)
{
    if (blocked() || !m_search.valid())
        return;
    setBusy(true);
    struct Made {
        Text text;
        qint64 count = 0;
    };
    later([text = m_text, search = m_search, with, newline = m_newline] {
        Made made;
        made.text = search.replaceAll(text, with, newline, nullptr, &made.count);
        return made;
    }, [this](const Made &made) {
        setBusy(false);
        if (made.count)
            swap(made.text, shape(), made.text.lineStart(qMin(m_text.lineOf(m_cursor), made.text.lines() - 1)));
        Q_EMIT replaced(made.count);
    });
}
