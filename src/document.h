// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "disk.h"
#include "search.h"
#include "vault.h"

#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QtQmlIntegration/qqmlintegration.h>
#include <memory>
#include <optional>

// One tab: a text, its file, its undo steps and where the cursor is.
// Everything slow is done by other threads on a copy that shares the pieces of the text.
class Document : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("made by Notepad")
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(QString path READ path NOTIFY titleChanged)
    Q_PROPERTY(bool modified READ modified NOTIFY modifiedChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged) // being read, or changed as a whole
    Q_PROPERTY(bool saving READ saving NOTIFY busyChanged)
    Q_PROPERTY(bool locked READ locked NOTIFY busyChanged) // isn't edited by mistake
    Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged) // changed, gone, binary, strange, damaged
    Q_PROPERTY(QString codec READ codec NOTIFY formatChanged)
    Q_PROPERTY(bool bom READ bom NOTIFY formatChanged)
    Q_PROPERTY(QString ending READ ending NOTIFY endingChanged) // LF, CRLF, CR, mixed
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged) // empty: by the name of the file
    Q_PROPERTY(double lines READ lines NOTIFY edited)
    Q_PROPERTY(double size READ size NOTIFY edited)
    Q_PROPERTY(double line READ line NOTIFY cursorChanged)
    Q_PROPERTY(double column READ column NOTIFY cursorChanged)
    Q_PROPERTY(double selected READ selected NOTIFY cursorChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY edited)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY edited)
    Q_PROPERTY(double matches READ matches NOTIFY matchesChanged)
    Q_PROPERTY(double match READ match NOTIFY matchesChanged) // the one that is selected, from 1; 0 for none or unknown
    Q_PROPERTY(bool searching READ searching NOTIFY matchesChanged)

public:
    explicit Document(Vault *vault, QObject *parent = nullptr);
    ~Document() override;

    QString id() const { return m_id; }
    QString title() const;
    QString path() const { return m_path; }
    bool modified() const { return m_modified; }
    bool busy() const { return m_busy; }
    bool saving() const { return m_saving; }
    bool locked() const { return m_locked; }
    QString notice() const { return m_notice; }
    QString codec() const { return m_format.codec; }
    bool bom() const { return m_format.bom; }
    Format format() const { return m_format; }
    QString ending() const { return m_ending; }
    QString newline() const { return m_newline; }
    QString language() const { return m_language; }
    void setLanguage(const QString &language);
    double lines() const { return m_text.lines(); }
    double size() const { return m_text.size(); }
    double line() const { return m_text.lineOf(m_cursor) + 1; }
    double column() const;
    double selected() const { return qAbs(m_cursor - m_anchor); }
    bool canUndo() const { return m_step > 0; }
    bool canRedo() const { return m_step < qsizetype(m_steps.size()); }
    double matches() const { return m_total; }
    double match() const;
    bool searching() const { return m_searching; }
    bool empty() const { return m_path.isEmpty() && !m_text.size() && !m_busy; } // nothing to keep

    const Text &text() const { return m_text; }
    qint64 cursor() const { return m_cursor; }
    qint64 anchor() const { return m_anchor; }
    qint64 selectionStart() const { return qMin(m_cursor, m_anchor); }
    qint64 selectionEnd() const { return qMax(m_cursor, m_anchor); }
    void setCursor(qint64 cursor, bool select = false);
    void setSelection(qint64 anchor, qint64 cursor);

    enum Kind { Typing, Erasing, Other };
    void edit(qint64 pos, qint64 size, const QString &with, Kind kind = Other); // the cursor goes to its end
    struct Edit {
        qint64 at;
        QString out, in;
    };
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    void breakTyping() { m_joinable = false; } // the next letter starts a new step

    // files
    void load(const QString &path, const QString &codec = {}, qint64 line = 0);
    Q_INVOKABLE void save(const QString &path, bool force = false);
    Q_INVOKABLE void reload(const QString &codec = {}); // can be undone
    Q_INVOKABLE void keepMine();
    Q_INVOKABLE void unlock();
    Q_INVOKABLE void dismissNotice();
    Q_INVOKABLE void setFormat(const QString &codec, bool bom);
    Q_INVOKABLE void setEnding(const QString &ending);
    Q_INVOKABLE QString letter(double at) const; // for a message
    Q_INVOKABLE void show(double at, double size = 0); // selects it
    Q_INVOKABLE void goTo(double line);
    void check(); // whether another program changed the file

    // search
    Q_INVOKABLE void look(const QString &what, bool cased, bool words, bool expression, bool jump);
    Q_INVOKABLE void step(int by);
    Q_INVOKABLE void replaceOne(const QString &with);
    Q_INVOKABLE void replaceAll(const QString &with);
    Q_INVOKABLE void stopLooking() { look({}, false, false, false, false); }
    const Search &search() const { return m_search; }

    // the vault
    void restore(const Vault::Kept &kept);
    void insertWhole(const QString &text); // a note from outside, unsaved
    bool keepNow(QString *why = nullptr); // waits
    void forget(); // the unsaved text isn't wanted any more
    void setOrder(int order) { m_order = order; }

    // where the view of it is
    qint64 top = 0;
    qreal topY = 0, left = 0;

Q_SIGNALS:
    void titleChanged();
    void modifiedChanged();
    void busyChanged();
    void noticeChanged();
    void formatChanged();
    void endingChanged();
    void languageChanged();
    void cursorChanged();
    void matchesChanged();
    void searchChanged();
    void edited(qint64 at, qint64 out, qint64 in);
    void moved(); // the cursor should be seen
    void loaded();
    void saved(const QString &path);
    void replaced(double count);
    void failed(const QString &what, const QString &why, double at); // at: the letter that can't be saved
    void unopened(const QString &what, const QString &why);
    void notKept(const QString &why);
    void kept();

private:
    struct Shape { // how it is written
        Format format;
        QString ending = QStringLiteral("LF"), newline = QStringLiteral("\n");
    };
    static void findEnding(const Text &text, Shape *shape);
    struct Step {
        QList<Edit> edits; // done in this order
        std::optional<Text> before, after; // instead of edits
        Shape shapeBefore, shapeAfter;
        qint64 cursorBefore = 0, anchorBefore = 0, cursorAfter = 0, anchorAfter = 0;
        Kind kind = Other;
        qint64 state = 0; // the text after it, and no other
        qint64 weight() const;
    };
    void apply(const Step &step, bool back);
    void push(Step &&step);
    void swap(const Text &text, const Shape &shape, qint64 cursor); // everything, as one step
    void change(); // after any edit
    void judge(); // is it modified?
    void setNotice(const QString &notice);
    void setBusy(bool busy);
    void setText(const Text &text, const Shape &shape);
    void setShape(const Shape &shape);
    Shape shape() const { return {m_format, m_ending, m_newline}; }
    qint64 state() const { return m_step ? m_steps[m_step - 1].state : m_base; }
    void setPath(const QString &path);
    bool blocked() const { return m_busy || m_locked; }
    void keepSoon();
    void keep();
    QJsonObject about() const;
    void count();
    void pick(qint64 at, qint64 size);
    template<typename Work, typename Done>
    void later(Work work, Done done);

    Vault *const m_vault;
    QString m_id, m_path, m_notice, m_language, m_ending = QStringLiteral("LF"), m_newline = QStringLiteral("\n");
    int m_order = 0;
    Text m_text;
    Format m_format, m_savedFormat;
    Disk::Stamp m_stamp, m_seen;
    qint64 m_cursor = 0, m_anchor = 0;
    std::vector<Step> m_steps;
    qsizetype m_step = 0;
    qint64 m_states = 0, m_base = 0, m_savedState = 0; // -1: no step leads back to what is in the file
    qint64 m_weight = 0;
    bool m_joinable = false, m_modified = false, m_busy = false, m_saving = false, m_locked = false;

    qint64 m_revision = 0;
    QTimer m_keeping;
    bool m_keepingNow = false, m_keepFailed = false;
    qint64 m_cost = 0; // ms that the last copy took

    Search m_search;
    std::shared_ptr<std::atomic_bool> m_stop;
    QList<std::pair<qint64, qint64>> m_found; // the first ones
    qint64 m_total = 0;
    bool m_searching = false, m_jump = false;
    int m_pending = 0; // steps asked for while it was still counting
    QTimer m_recount;
};
