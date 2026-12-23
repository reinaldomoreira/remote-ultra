#include "clipboardwindow.h"

#include <QDebug>
#include <QFile>
#include <QSaveFile>

#include <utility>

SentRecord::SentRecord(const QString& path, const QByteArray& loginSession) :
    m_Path(path),
    m_LoginSession(loginSession)
{
}

QByteArray SentRecord::entry(qint64 change) const
{
    return m_LoginSession + " " + QByteArray::number(change);
}

bool SentRecord::contains(qint64 change) const
{
    QFile file(m_Path);
    return file.open(QIODevice::ReadOnly) && file.readAll() == entry(change);
}

void SentRecord::set(qint64 change) const
{
    QSaveFile file(m_Path);
    if (!file.open(QIODevice::WriteOnly) || file.write(entry(change)) < 0 || !file.commit()) {
        qWarning() << "Could not record the clipboard item sent:" << file.errorString();
    }
}

ClipboardWindow::ClipboardWindow(LocalClipboard clipboard, SentRecord sent,
                                 std::function<void(const ClipboardItem&, qint64)> send,
                                 std::function<void(quint64)> fetch) :
    m_Clipboard(std::move(clipboard)),
    m_Sent(std::move(sent)),
    m_Send(std::move(send)),
    m_Fetch(std::move(fetch))
{
}

void ClipboardWindow::arriving(quint64 seq)
{
    // Announced again when it is fetched or its download is retried: what was decided about it stands
    if (seq != m_LastSeq) {
        m_LastSeq = seq;
        m_Pending = Pending { seq, m_Clipboard.changeCount(), std::nullopt };
    }
}

void ClipboardWindow::received(quint64 seq, const ClipboardItem& item)
{
    if (m_Pending && m_Pending->seq == seq) {
        m_Pending->item = item;
    }
}

void ClipboardWindow::focused(bool canSend)
{
    const qint64 change = m_Clipboard.changeCount();
    if (m_Pending && m_Pending->change == change) {
        if (!m_Pending->item) {
            m_Fetch(m_Pending->seq);
            return;
        }
        m_Clipboard.write(ClipboardData::toMime(*m_Pending->item));
        m_Pending.reset();
        m_SeenChange = m_Clipboard.changeCount();
        return;
    }
    m_Pending.reset();

    if (!canSend || change == m_SeenChange) {
        return;
    }
    if (m_Sent.contains(change)) {
        m_SeenChange = change;
        return;
    }

    // Read again if the count moved meanwhile. On Windows it also grows when an app renders its content on demand,
    // for this very read, and the record must hold the final one.
    std::optional<ClipboardItem> item;
    for (int attempt = 0; attempt < 2; attempt++) {
        m_SeenChange = m_Clipboard.changeCount();
        const QMimeData* mime = m_Clipboard.read();
        item = mime ? ClipboardData::fromMime(*mime) : std::nullopt;
        // Checked again: it may have changed while it was being read
        mime = m_Clipboard.read();
        if (!item || mime == nullptr || ClipboardData::isSensitive(*mime)) {
            return;
        }
        if (m_Clipboard.changeCount() == m_SeenChange) {
            break;
        }
    }
    m_Send(*item, m_SeenChange);
}
