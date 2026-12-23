#include "clipboardsync.h"
#include "hostlock.h"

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

ClipboardSync::ClipboardSync(NvComputer* computer, const char* rikey, bool enabled)
{
    // On Linux it needs SDL3's clipboard functions: Qt can't reach the clipboard while its event loop is
    // suspended, and SDL2 has neither images nor the marker and the password hint.
#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
    if (!enabled || computer->isNvidiaServerSoftware) {
        return;
    }

    NvHTTP http(computer);
    m_Worker = new ClipboardWorker(http.m_BaseUrlHttps, IdentityManager::get()->getSslConfig(), http.serverCert(),
                                   ClipboardData::sessionToken(QByteArray(rikey, 16)));
    m_Worker->moveToThread(&m_Thread);
    QObject::connect(&m_Thread, &QThread::started, m_Worker, &ClipboardWorker::start);
    QObject::connect(&m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);

    const SentRecord sent(hostFilePath(computer->uuid, "clipboard"), loginSession());
    const LocalClipboard clipboard {
        clipboardChangeCount,
        []() { return clipboardIsConcealed() ? nullptr : QGuiApplication::clipboard()->mimeData(); },
        [](QMimeData* mime) { QGuiApplication::clipboard()->setMimeData(mime); },
    };
    m_Window = std::make_unique<ClipboardWindow>(clipboard, sent,
        [worker = m_Worker](const ClipboardItem& item, qint64 change) {
            QMetaObject::invokeMethod(worker, [=]() { worker->send(item, change); }, Qt::QueuedConnection);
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
        SDL_Event event = {};
        event.type = SDL_USEREVENT;
        event.user.code = SDL_CODE_CLIPBOARD;
        SDL_PushEvent(&event);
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
    QObject::connect(m_Worker, &ClipboardWorker::sent, [sent](qint64 change) { sent.set(change); });

    m_Thread.start(QThread::LowPriority);
#else
    Q_UNUSED(computer)
    Q_UNUSED(rikey)
    Q_UNUSED(enabled)
#endif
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
