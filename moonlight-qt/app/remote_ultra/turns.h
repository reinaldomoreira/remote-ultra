#pragma once

#include <QHash>
#include <QJsonObject>
#include <QStringList>

// When each computer may be asked through the account again. Times are seconds of a clock that nobody sets
class Turns
{
public:
    static constexpr int LIMIT = 60; // between two questions that may have reached it
    static constexpr int SOON = 5;
    static constexpr int UNANSWERED = 10;
    static constexpr int MAX_WAIT = 300;

    bool mayStart(const QString& key, qint64 now) const { return now >= m_Next.value(key, now); }

    void started(const QString& key, qint64 now)
    {
        m_Next[key] = now + LIMIT;
        m_Due.remove(key);
    }

    // The question can't have reached it, so it doesn't count. Again after 5, 10, 20... seconds
    void missed(const QString& key, qint64 now)
    {
        int& misses = m_Misses[key];
        m_Next[key] = now + SOON;
        m_Due[key] = now + qMin(MAX_WAIT, SOON << qMin(misses++, 6));
    }

    // What came of a question. Whether it is asked again soon by itself
    bool answered(const QString& key, const QJsonObject& answer, qint64 now)
    {
        if (answer["unanswered"].toBool()) { // it may have reached it or not: soon once, and then the minute counts
            const int before = m_Unanswered[key]++;
            if (before == 0) {
                m_Next[key] = m_Due[key] = now + UNANSWERED;
            }
            else if (before == 1) {
                want(key); // the one after the minute, whose place the soon one took
            }
            return before == 0;
        }
        if (!answer["unreached"].toBool()) {
            m_Unanswered.remove(key);
            m_Misses.remove(key);
            return false;
        }
        if (answer["code"] != "no_mailbox") { // the mailbox said so
            m_Unanswered.remove(key);
        }
        missed(key, now);
        return true;
    }

    void want(const QString& key) { m_Due[key] = m_Next.value(key); } // once more, as soon as it may
    void lift(const QString& key) { m_Next.remove(key); }
    void wantNone() { m_Due.clear(); }
    bool isWaiting() const { return !m_Due.isEmpty(); }

    // Those whose time has come, once
    QStringList take(qint64 now)
    {
        QStringList due;
        for (auto it = m_Due.begin(); it != m_Due.end();) {
            if (now >= it.value()) {
                due.append(it.key());
                it = m_Due.erase(it);
            }
            else {
                ++it;
            }
        }
        return due;
    }

private:
    QHash<QString, qint64> m_Next;
    QHash<QString, qint64> m_Due;
    QHash<QString, int> m_Misses;
    QHash<QString, int> m_Unanswered; // since the last answer
};
