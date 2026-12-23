#include "clipboardwindow.h"

#include <QDebug>
#include <QFile>
#include <QSaveFile>

#include <utility>

SentRecord::SentRecord(const QString& path) :
    m_Path(path)
{
}

bool SentRecord::contains(const QByteArray& identity) const
{
    QFile file(m_Path);
    return !identity.isEmpty() && file.open(QIODevice::ReadOnly) && file.readAll() == identity;
}

void SentRecord::set(const QByteArray& identity) const
{
    if (identity.isEmpty()) {
        if (!QFile::remove(m_Path) && QFile::exists(m_Path)) {
            qWarning() << "Could not clear the record of the clipboard item sent";
        }
        return;
    }

    QSaveFile file(m_Path);
    if (!file.open(QIODevice::WriteOnly) || file.write(identity) < 0 || !file.commit()) {
        qWarning() << "Could not record the clipboard item sent:" << file.errorString();
    }
}

ClipboardWindow::ClipboardWindow(LocalClipboard clipboard, SentRecord sent,
                                 std::function<void(const ClipboardItem&, const QByteArray&)> send,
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
    if (!canSend && !m_Pending) {
        return; // looking at the clipboard can take a while on Linux
    }

    const qint64 change = m_Clipboard.changeCount();
    if (m_Pending && m_Pending->change == change) {
        if (!m_Pending->item) {
            m_Fetch(m_Pending->seq);
            return;
        }
        m_Clipboard.write(*m_Pending->item);
        m_Sent.set({}); // as below
        m_Pending.reset();
        m_SeenChange = m_Clipboard.changeCount();
        return;
    }
    m_Pending.reset();

    if (!canSend || change == m_SeenChange) {
        return;
    }
    if (m_Sent.contains(m_Clipboard.identity())) {
        m_SeenChange = change;
        return;
    }
    m_Sent.set({}); // something else was copied: if the recorded content comes back, it is meant for the host

    // Read again if the count moved meanwhile. On Windows it also grows when an app renders its content on demand,
    // for this very read, and the record must hold the final one.
    std::optional<ClipboardItem> item;
    QByteArray identity;
    for (int attempt = 0; attempt < 2; attempt++) {
        m_SeenChange = m_Clipboard.changeCount();
        identity = m_Clipboard.identity(); // before the content: too old only means sending it again
        item = m_Clipboard.read();
        if (!item) {
            return;
        }
        if (m_Clipboard.changeCount() == m_SeenChange) {
            break;
        }
    }
    m_Send(*item, identity);
}
