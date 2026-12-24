#include "clipboardsync.h"
#include "hostlock.h"
#include "streamtext.h"

#include "backend/nvcomputer.h"

#include "SDL_compat.h"

#include <QClipboard>
#include <QGuiApplication>

#include <utility>

#if defined(Q_OS_WIN32)
#include <windows.h>

static qint64 clipboardChangeCount()
{
    return GetClipboardSequenceNumber();
}

static bool clipboardIsConcealed()
{
    return false; // ClipboardData::isSensitive() sees the Windows formats
}

// Unlike the session id, not reused by the next login
static QByteArray loginSession()
{
    TOKEN_STATISTICS statistics = {};
    HANDLE token;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        DWORD size;
        GetTokenInformation(token, TokenStatistics, &statistics, sizeof(statistics), &size);
        CloseHandle(token);
    }
    return QByteArray::number(qint64(statistics.AuthenticationId.HighPart) << 32 |
                              statistics.AuthenticationId.LowPart);
}
#elif defined(Q_OS_MACOS)
// clipboardsync_macos.mm
qint64 clipboardChangeCount();
bool clipboardIsConcealed();

static QByteArray loginSession()
{
    return QSysInfo::bootUniqueId();
}
#endif

#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
static std::optional<ClipboardItem> readClipboard()
{
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || clipboardIsConcealed()) {
        return std::nullopt;
    }
    const auto item = ClipboardData::fromMime(*mime);
    // Checked again: it may have changed while it was being read
    mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || ClipboardData::isSensitive(*mime) || clipboardIsConcealed()) {
        return std::nullopt;
    }
    return item;
}

LocalClipboard ClipboardSync::localClipboard()
{
    return {
        clipboardChangeCount,
        readClipboard,
        [](const ClipboardItem& item) { QGuiApplication::clipboard()->setMimeData(ClipboardData::toMime(item)); },
        // The system counts the changes for every process, but starts over at each login
        []() { return loginSession() + " " + QByteArray::number(clipboardChangeCount()); },
    };
}
#else
LocalClipboard ClipboardSync::localClipboard()
{
    return {
        [this]() { return m_Sdl3->changeCount(); },
        [this]() { return m_Sdl3->takeItem(); },
        [this](const ClipboardItem& item) {
            if (!m_Sdl3->write(item)) {
                m_Notify(StreamText::tr("What was copied on the host can't be pasted here"));
            }
        },
        [this]() { return m_Sdl3->identity(); },
    };
}
#endif

static void pushClipboardEvent()
{
    SDL_Event event = {};
    event.type = SDL_USEREVENT;
    event.user.code = SDL_CODE_CLIPBOARD;
    SDL_PushEvent(&event);
}

ClipboardSync::ClipboardSync(NvComputer* computer, const char* rikey, bool enabled,
                             std::function<void(const QString&)> notify) :
    m_Notify(std::move(notify))
{
    if (!enabled || computer->isNvidiaServerSoftware) {
        return;
    }

#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)
    if (!Sdl3Clipboard::isSupported()) {
        return;
    }
    m_Sdl3 = std::make_unique<Sdl3Clipboard>(pushClipboardEvent);
#endif

    NvHTTP http(computer);
    m_Worker = new ClipboardWorker(http.m_BaseUrlHttps, NvHTTP::getSslConfig(http.serverCert()), http.serverCert(),
                                   ClipboardData::sessionToken(QByteArray(rikey, 16)));
    m_Worker->moveToThread(&m_Thread);
    QObject::connect(&m_Thread, &QThread::started, m_Worker, &ClipboardWorker::start);
    QObject::connect(&m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);

    const SentRecord sent(hostFilePath(computer->uuid, "clipboard"));
    m_Window = std::make_unique<ClipboardWindow>(localClipboard(), sent,
        [worker = m_Worker](const ClipboardItem& item, const QByteArray& identity) {
            QMetaObject::invokeMethod(worker, [=]() { worker->send(item, identity); }, Qt::QueuedConnection);
        },
        [worker = m_Worker](quint64 seq) {
            QMetaObject::invokeMethod(worker, [=]() { worker->fetch(seq); }, Qt::QueuedConnection);
        });

    // These run on the worker thread
    auto pushEvent = [this](std::function<void(ClipboardWindow&)> apply) {
        {
            QMutexLocker locker(&m_EventsLock);
            m_Events.push_back(std::move(apply));
        }
        pushClipboardEvent();
    };
    QObject::connect(m_Worker, &ClipboardWorker::ready, [this, pushEvent]() {
        m_Ready = true;
        pushEvent([](ClipboardWindow&) {});
    });
    QObject::connect(m_Worker, &ClipboardWorker::stopped, [this]() { m_Ready = false; });
    QObject::connect(m_Worker, &ClipboardWorker::arriving, [pushEvent](quint64 seq) {
        pushEvent([seq](ClipboardWindow& window) { window.arriving(seq); });
    });
    QObject::connect(m_Worker, &ClipboardWorker::received, [pushEvent](quint64 seq, const ClipboardItem& item) {
        pushEvent([seq, item](ClipboardWindow& window) { window.received(seq, item); });
    });
    QObject::connect(m_Worker, &ClipboardWorker::failed, [this, pushEvent](const QString& notice) {
        pushEvent([this, notice](ClipboardWindow&) { m_Notify(notice); });
    });
    QObject::connect(m_Worker, &ClipboardWorker::sent, [sent](const QByteArray& identity) { sent.set(identity); });

    m_Thread.start(QThread::LowPriority);
}

ClipboardSync::~ClipboardSync()
{
    m_Thread.quit();
    m_Thread.wait();
}

void ClipboardSync::onFocusGained()
{
    if (m_Window) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker]() { worker->setFocused(true); }, Qt::QueuedConnection);
        m_Window->focused(m_Ready); // handleEvent() comes back here once it is
    }
}

void ClipboardSync::onFocusLost()
{
    if (m_Window) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker]() { worker->setFocused(false); }, Qt::QueuedConnection);
    }
}

void ClipboardSync::handleEvent()
{
    std::vector<std::function<void(ClipboardWindow&)>> events;
    {
        QMutexLocker locker(&m_EventsLock);
        events.swap(m_Events);
    }

    for (const auto& apply : events) {
        apply(*m_Window);
    }
    if (SDL_GetKeyboardFocus() != nullptr) {
        onFocusGained();
    }
}
