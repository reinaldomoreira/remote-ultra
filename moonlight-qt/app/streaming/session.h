#pragma once

#include <QHostAddress>
#include <QMap>
#include <QSemaphore>
#include <QQuickWindow>

#include <Limelight.h>
#include <opus_multistream.h>
#include "backend/nvcomputer.h"
#include "settings/streamingpreferences.h"
#include "input/input.h"
#include "video/decoder.h"
#include "audio/renderers/renderer.h"
#include "video/overlaymanager.h"
#include "remote_ultra/filetransfer.h"
#include "remote_ultra/hostlock.h"
#include "remote_ultra/menu.h"
#include "remote_ultra/microphone.h"
#include "remote_ultra/networkreport.h"
#include "remote_ultra/reconnect.h"
#include "remote_ultra/windowstate.h"

#include <atomic>
#include <memory>

class SupportedVideoFormatList : public QList<int>
{
public:
    operator int() const
    {
        int value = 0;

        for (const int v : *this) {
            value |= v;
        }

        return value;
    }

    void
    removeByMask(int mask)
    {
        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                this->removeAt(i);
            }
            else {
                i++;
            }
        }
    }

    void
    deprioritizeByMask(int mask)
    {
        QList<int> deprioritizedList;

        int i = 0;
        while (i < this->length()) {
            if (this->value(i) & mask) {
                deprioritizedList.append(this->takeAt(i));
            }
            else {
                i++;
            }
        }

        this->append(std::move(deprioritizedList));
    }

    int maskByServerCodecModes(int serverCodecModes)
    {
        int mask = 0;

        const QMap<int, int> mapping = {
            {SCM_H264, VIDEO_FORMAT_H264},
            {SCM_H264_HIGH8_444, VIDEO_FORMAT_H264_HIGH8_444},
            {SCM_HEVC, VIDEO_FORMAT_H265},
            {SCM_HEVC_MAIN10, VIDEO_FORMAT_H265_MAIN10},
            {SCM_HEVC_REXT8_444, VIDEO_FORMAT_H265_REXT8_444},
            {SCM_HEVC_REXT10_444, VIDEO_FORMAT_H265_REXT10_444},
            {SCM_AV1_MAIN8, VIDEO_FORMAT_AV1_MAIN8},
            {SCM_AV1_MAIN10, VIDEO_FORMAT_AV1_MAIN10},
            {SCM_AV1_HIGH8_444, VIDEO_FORMAT_AV1_HIGH8_444},
            {SCM_AV1_HIGH10_444, VIDEO_FORMAT_AV1_HIGH10_444},
        };

        for (QMap<int, int>::const_iterator it = mapping.cbegin(); it != mapping.cend(); ++it) {
            if (serverCodecModes & it.key()) {
                mask |= it.value();
                serverCodecModes &= ~it.key();
            }
        }

        // Make sure nobody forgets to update this for new SCM values
        SDL_assert(serverCodecModes == 0);

        int val = *this;
        return val & mask;
    }
};

class Session : public QObject
{
    Q_OBJECT

    friend class SdlInputHandler;
    friend class DeferredSessionCleanupTask;
    friend class AsyncConnectionStartThread;

public:
    explicit Session(QSharedPointer<NvComputer> computer, NvApp& app, StreamingPreferences *preferences = nullptr);
    virtual ~Session();

    Q_INVOKABLE bool initialize(QQuickWindow* qtWindow);
    Q_INVOKABLE void start();
    Q_INVOKABLE void interrupt();
    Q_PROPERTY(QStringList launchWarnings MEMBER m_LaunchWarnings NOTIFY launchWarningsChanged);

    static
    void getDecoderInfo(SDL_Window* window,
                        bool& isHardwareAccelerated, bool& isFullScreenOnly,
                        bool& isHdrSupported, QSize& maxResolution);

    static Session* get()
    {
        return s_ActiveSession;
    }

    Overlay::OverlayManager& getOverlayManager()
    {
        return m_OverlayManager;
    }

    void flushWindowEvents();

    void setShouldExit(bool quitHostApp = false);

    void notifyFrameReceived();

signals:
    void stageStarting(QString stage);

    void stageFailed(QString stage, int errorCode, QString failingPorts);

    void connectionStarted();

    void displayLaunchError(QString text);

    void quitStarting();

    void sessionFinished(int portTestResult);

    void launchWarningsChanged();

private:
    void exec();

    void handleConnectionTerminated(int errorCode);

    void dispatchDeferredCleanup();

    bool startConnectionAsync();

    bool validateLaunch(SDL_Window* testWindow);

    void emitLaunchWarning(QString text);

    bool populateDecoderProperties(SDL_Window* window);

    IAudioRenderer* createAudioRenderer(const POPUS_MULTISTREAM_CONFIGURATION opusConfig);

    bool initializeAudioRenderer();

    bool testAudio(int audioConfiguration);

    int getAudioRendererCapabilities(int audioConfiguration);

    void getWindowDimensions(int desiredWidth, int desiredHeight, bool onlyPixelPerfect,
                             int& x, int& y,
                             int& width, int& height);

    void toggleFullscreen();

    void notifyMouseEmulationMode(bool enabled);

    void updateOptimalWindowDisplayMode();

    // Implemented in remote_ultra/session_hooks.cpp
    void startHooks();
    bool acquireLaunchLocks();
    bool shouldPlayAudio();
    void restoreWindow(int& x, int& y, int& width, int& height, Uint32& windowFlags);
    void windowRecreated();
    void rememberWindow();
    void saveWindow();
    void minimizeWindow();
    void startFiles();
    void stopFiles();
    void showFilesStatus();
    bool handleMenuEvent(const SDL_Event& event);
    void relaunch(const NvApp& app, int bitrateKbps);
    void pushQuitEvent();
    void launchFinished();
    int launchTimeLimit() const;
    void attemptFailed(const QString& stage, int error);
    bool retryLaunch();
    bool connectionLost(int errorCode, Uint32 lostTicks);
    bool checkConnection();
    std::optional<Reconnect::Retry> planReconnect(int errorCode) const;
    void reconnect(const Reconnect::Retry& retry);
    int fullBitrateKbps() const;
    void redrawOverlay();
    void refreshStatusOverlay();
    void showClipboardNotice(const QString& text);
    QString microphoneLine() const;
    void updateMicrophone();
    void stopMicrophone();
    void finishHooks();

    enum class DecoderAvailability {
        None,
        Software,
        Hardware
    };

    static
    DecoderAvailability getDecoderAvailability(SDL_Window* window,
                                               StreamingPreferences::VideoDecoderSelection vds,
                                               int videoFormat, int width, int height, int frameRate);

    static
    bool chooseDecoder(StreamingPreferences::VideoDecoderSelection vds,
                       StreamingPreferences::RendererSelection renderer,
                       SDL_Window* window, int videoFormat, int width, int height,
                       int frameRate, bool enableVsync, bool enableFramePacing,
                       bool testOnly,
                       IVideoDecoder*& chosenDecoder);

    static
    void clStageStarting(int stage);

    static
    void clStageFailed(int stage, int errorCode);

    static
    void clConnectionTerminated(int errorCode);

    static
    void clRumble(unsigned short controllerNumber, unsigned short lowFreqMotor, unsigned short highFreqMotor);

    static
    void clConnectionStatusUpdate(int connectionStatus);

    static
    void clSetHdrMode(bool enabled);

    static
    void clRumbleTriggers(uint16_t controllerNumber, uint16_t leftTrigger, uint16_t rightTrigger);

    static
    void clSetMotionEventState(uint16_t controllerNumber, uint8_t motionType, uint16_t reportRateHz);

    static
    void clSetControllerLED(uint16_t controllerNumber, uint8_t r, uint8_t g, uint8_t b);

    static
    void clSetAdaptiveTriggers(uint16_t controllerNumber, uint8_t eventFlags, uint8_t typeLeft, uint8_t typeRight, uint8_t *left, uint8_t *right);

    static
    int arInit(int audioConfiguration,
               const POPUS_MULTISTREAM_CONFIGURATION opusConfig,
               void* arContext, int arFlags);

    static
    void arCleanup();

    static
    void arDecodeAndPlaySample(char* sampleData, int sampleLength);

    static
    int drSetup(int videoFormat, int width, int height, int frameRate, void*, int);

    static
    void drCleanup();

    static
    int drSubmitDecodeUnit(PDECODE_UNIT du);

    StreamingPreferences* m_Preferences;
    bool m_IsFullScreen;
    SupportedVideoFormatList m_SupportedVideoFormats; // Sorted in order of descending priority
    STREAM_CONFIGURATION m_StreamConfig;
    DECODER_RENDERER_CALLBACKS m_VideoCallbacks;
    AUDIO_RENDERER_CALLBACKS m_AudioCallbacks;
    QSharedPointer<NvComputer> m_Computer;
    NvApp m_App;
    SDL_Window* m_Window;
    IVideoDecoder* m_VideoDecoder;
    SDL_mutex* m_DecoderLock;
    bool m_AudioMuted;
    Uint32 m_FullScreenFlag;
    QQuickWindow* m_QtWindow;
    bool m_UnexpectedTermination;
    int m_TerminationErrorCode;
    SdlInputHandler* m_InputHandler;
    int m_MouseEmulationRefCount;
    int m_FlushingWindowEventsRef;
    QStringList m_LaunchWarnings;
    bool m_ShouldExit;

    bool m_AsyncConnectionSuccess;
    int m_PortTestResults;

    int m_ActiveVideoFormat;
    int m_ActiveVideoWidth;
    int m_ActiveVideoHeight;
    int m_ActiveVideoFrameRate;

    OpusMSDecoder* m_OpusDecoder;
    IAudioRenderer* m_AudioRenderer;
    OPUS_MULTISTREAM_CONFIGURATION m_ActiveAudioConfig;
    OPUS_MULTISTREAM_CONFIGURATION m_OriginalAudioConfig;
    int m_AudioSampleCount;
    Uint32 m_DropAudioEndTime;

    Overlay::OverlayManager m_OverlayManager;

    QVector<NvApp> m_Monitors;
    std::unique_ptr<StreamMenu> m_Menu;
    bool m_CanReopen = true;
    bool m_MenuOpen = false; // the menu, or its notice, uses the overlay
    bool m_MenuNotice = false;
    std::unique_ptr<AudioTurn> m_AudioTurn; // null: always our turn
    std::unique_ptr<HostLock> m_LaunchLock;
    std::unique_ptr<HostLock> m_WindowLock;
    std::optional<QPoint> m_RestoredPosition;
    std::unique_ptr<Microphone> m_Microphone; // null on a stock host
    QString m_MicrophoneText; // in the status overlay
    bool m_MicrophoneCutOff = false; // the stream ended with it on, and the user was not told yet
    std::unique_ptr<FileTransfer> m_Files;
    int m_FilesChanges = 0; // FileTransfer::Status::changes on the overlay
    Uint32 m_FilesChangeTicks = 0;
    QByteArray m_FilesText; // in the status overlay
    QString m_ClipboardNotice; // in the status overlay
    Uint32 m_ClipboardNoticeTicks = 0;
    bool m_AccessChecked = false;
    QString m_AccessNotice; // in the status overlay
    std::shared_ptr<std::atomic<bool>> m_CtrlAltDelFailed = std::make_shared<std::atomic<bool>>(false); // and the user was not told yet
    bool m_GamepadAdded = false; // and not yet checked whether the host can take it
    bool m_GamepadTold = false; // that it can't, in this stream or in another window
    QString m_GamepadNotice; // in the status overlay
    Uint32 m_GamepadNoticeTicks = 0;
    int m_RelaunchAppId = 0;
    QStringList m_RelaunchArguments; // not empty: reopen the stream when this one ends
    QString m_ReconnectAttempt; // for the process that they start, empty if the user asked for it

    NetworkReport::Attempt m_Attempt;
    Uint32 m_AttemptTicks = 0; // 0: it never began
    std::atomic<Uint32> m_FirstFrameTicks { 0 }; // 0: none yet
    std::atomic<Uint32> m_LastFrameTicks { 0 };
    std::atomic<Uint32> m_LastAudioTicks { 0 };
    std::atomic<Uint32> m_ConnectedTicks { 0 }; // 0: not yet
    bool m_NoVideo = false; // the status overlay says so
    bool m_LoweredNotice = false; // the status overlay tells that the bitrate was lowered
    bool m_PoorNotice = false; // the status overlay warns about the connection
    std::atomic<bool> m_PoorConnection { false }; // and the user wants to know
    std::optional<WindowState::State> m_WindowState; // while it was last not minimized
    bool m_Minimized = false; // the window, or the one that this process continues
    std::atomic<bool> m_Interrupted { false };
    std::atomic<bool> m_Terminated { false };
    Reconnect::Retry m_TerminationRetry; // valid once m_Terminated is set
    QHostAddress m_LocalAddress; // of the route to the host
    QHostAddress m_HostAddress;
    Uint32 m_LastAddressCheckTicks = 0;

    static CONNECTION_LISTENER_CALLBACKS k_ConnCallbacks;
    static Session* s_ActiveSession;
    static QSemaphore s_ActiveSessionSemaphore;
};
