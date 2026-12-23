#pragma once

#include "hostlock.h"

#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QThread>
#include <QTimer>
#include <QUdpSocket>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

struct OpusEncoder;

// SDL user event that wakes the stream's event loop: Microphone::overlayText() may have changed
#define SDL_CODE_MICROPHONE 121

// The microphone of this computer. Both functions run on the worker's thread.
struct MicrophoneSource
{
    // Delivers 16-bit mono sound at 48 kHz, in blocks of any size and on any thread, until close().
    // Returns why it could not open, or nothing if it did.
    std::function<QString(std::function<void(const QByteArray&)>)> open;
    std::function<void()> close;
};

namespace MicrophoneData
{
    enum class State { Off, Starting, On };

    // rikey: the 16 bytes of the stream's remote input key
    QByteArray key(const QByteArray& rikey);
    QByteArray id(const QByteArray& rikey);

    // A datagram for the host. A sequence number must never be used twice with the same key.
    QByteArray packet(const QByteArray& key, const QByteArray& id, quint64 sequence, const QByteArray& payload);

    // Text of the host in one line of ASCII, all that the font of the overlay has: letters lose their accents,
    // and what is left beyond ASCII, control and bidirectional characters included, is dropped.
    QString forOverlay(const QString& text, int maxLength);

    // The device name that the host sent as percent-encoded UTF-8. Empty if missing or invalid.
    QString deviceName(const QByteArray& header);

    MicrophoneSource systemSource();
}

// Takes the microphone to the host: asks over its paired HTTPS server, then sends UDP. Lives on its own thread,
// one for each stream: the sequence numbers must go on for as long as its key is in use.
class MicrophoneWorker : public QObject
{
    Q_OBJECT

public:
    using State = MicrophoneData::State;

    MicrophoneWorker(const QUrl& hostUrl, const QSslConfiguration& sslConfig, const QSslCertificate& serverCert,
                     const QByteArray& rikey, const QString& hostUuid, const MicrophoneSource& source);
    ~MicrophoneWorker();

    void start();
    void setWanted(bool wanted);

    int m_CheckMs = 10000; // changed only by the tests

signals:
    // notice: for the user, may be empty
    void changed(MicrophoneData::State state, const QString& notice);

private:
    void ask();
    void answered(QNetworkReply* reply);
    QString begin(QNetworkReply* reply);
    void check();
    static QString refusal(QNetworkReply* reply);
    void giveUp(const QString& notice);
    void release();
    void closeSource();
    void send(const QByteArray& sound);
    QNetworkReply* post(int timeoutMs);
    QNetworkReply* request(const QByteArray& verb, int timeoutMs);

    QUrl m_Url;
    QSslConfiguration m_SslConfig;
    QSslCertificate m_ServerCert;
    QByteArray m_Token;
    QByteArray m_Key;
    QByteArray m_Id;
    MicrophoneSource m_Source;
    HostLock m_Lock;
    std::unique_ptr<OpusEncoder, void (*)(OpusEncoder*)> m_Encoder;

    QNetworkAccessManager* m_Nam = nullptr;
    QPointer<QNetworkReply> m_Post;
    QUdpSocket* m_Socket = nullptr;
    QTimer* m_CheckTimer = nullptr;
    QByteArray m_Sound; // less than one packet
    quint64 m_Sequence = 0;
    bool m_Wanted = false;
    bool m_Busy = false; // a request is on its way
    bool m_On = false;
};

// The microphone of one stream, off until setWanted(). Used on the main thread only.
class Microphone
{
public:
    static constexpr quint32 NOTICE_MS = 10000;

    explicit Microphone(MicrophoneWorker* worker); // takes it over
    ~Microphone();
    Q_DISABLE_COPY(Microphone)

    void setWanted(bool wanted);
    MicrophoneData::State state();

    // Shown for NOTICE_MS from now on
    void setNotice(const QString& notice);
    // What the overlay must show, empty for nothing. now: SDL_GetTicks()
    QString overlayText(quint32 now);

private:
    QThread m_Thread;
    MicrophoneWorker* m_Worker;

    QMutex m_Lock; // of what follows
    MicrophoneData::State m_State = MicrophoneData::State::Off;
    QString m_Notice;
    std::optional<quint32> m_NoticeTicks; // when it was first shown
};
