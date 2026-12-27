#include "runner.h"

#include "streaming/input/input.h"

#include <Limelight.h>

QAtomicInt g_AsyncLoggingEnabled; // main.cpp has it for streamutils.cpp

static QStringList s_Sent;

int LiSendMousePositionEvent(short x, short y, short width, short height)
{
    s_Sent << QString("at %1,%2 of %3x%4").arg(x).arg(y).arg(width).arg(height);
    return 0;
}

int LiSendMouseButtonEvent(char action, int)
{
    s_Sent << (action == BUTTON_ACTION_PRESS ? "press" : "release");
    return 0;
}

int LiSendMouseMoveEvent(short, short) { s_Sent << "move"; return 0; }
int LiSendScrollEvent(signed char) { s_Sent << "scroll"; return 0; }
int LiSendHScrollEvent(signed char) { s_Sent << "scroll"; return 0; }
int LiSendHighResScrollEvent(short) { s_Sent << "scroll"; return 0; }
int LiSendHighResHScrollEvent(short) { s_Sent << "scroll"; return 0; }

// What mouse.cpp needs of input.cpp
SdlInputHandler::SdlInputHandler(StreamingPreferences&, int streamWidth, int streamHeight, const QString& mouseMode)
    : m_Window(nullptr), m_SwapMouseButtons(false), m_ReverseScrollDirection(false), m_NeedsManualCaptureOnLeave(false),
      m_MouseWasInVideoRegion(false), m_PendingMouseButtonsAllUpOnVideoRegionLeave(false),
      m_KeyMap(KeyMap::Os::Unknown, KeyMap::Os::Unknown, false, false), m_FakeMouseCaptureActive(true),
      m_MouseCursorCapturedVisibilityState(SDL_DISABLE), m_StreamWidth(streamWidth), m_StreamHeight(streamHeight),
      m_AbsoluteMouseMode(mouseMode == "absolute")
{
}
SdlInputHandler::~SdlInputHandler() {}
void SdlInputHandler::setWindow(SDL_Window* window) { m_Window = window; }
bool SdlInputHandler::isCaptureActive() { return m_FakeMouseCaptureActive; }
void SdlInputHandler::setCaptureActive(bool active) { m_FakeMouseCaptureActive = active; }
void SdlInputHandler::sendModifierKeys(const QList<KeyMap::ModifierKey>&) {}

// A window of 1280x800 with a stream of 1280x720: black bars of 40 above and below
class TestMousePosition : public QObject
{
    Q_OBJECT

    SDL_Window* m_Window = nullptr;
    std::unique_ptr<SdlInputHandler> m_Input;

    void open(const QString& mouseMode)
    {
        m_Input = std::make_unique<SdlInputHandler>(*StreamingPreferences::get(), 1280, 720, mouseMode);
        m_Input->setWindow(m_Window);
    }

    void move(Uint32 time, int x, int y)
    {
        SDL_MouseMotionEvent event = {};
        event.type = SDL_MOUSEMOTION;
        event.timestamp = time;
        event.x = x;
        event.y = y;
        m_Input->handleMouseMotionEvent(&event);
    }

    // Where SDL and, on macOS, the system have the mouse, without a motion that the client sees
    void place(int x, int y)
    {
        SDL_WarpMouseInWindow(m_Window, x, y);
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        int nowX, nowY;
        SDL_GetMouseState(&nowX, &nowY);
        QCOMPARE(QPoint(nowX, nowY), QPoint(x, y));
    }

    void button(Uint32 time, bool down, int x, int y)
    {
        place(x, y);
        SDL_MouseButtonEvent event = {};
        event.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        event.timestamp = time;
        event.button = SDL_BUTTON_LEFT;
        event.state = down ? SDL_PRESSED : SDL_RELEASED;
        event.x = x;
        event.y = y;
        m_Input->handleMouseButtonEvent(&event);
    }

    void scroll(Uint32 time)
    {
        SDL_MouseWheelEvent event = {};
        event.type = SDL_MOUSEWHEEL;
        event.timestamp = time;
        event.y = 1;
#if SDL_VERSION_ATLEAST(2, 0, 18)
        event.preciseY = 1;
#endif
        m_Input->handleMouseWheelEvent(&event);
    }

private slots:
    void initTestCase()
    {
        QCOMPARE(SDL_VideoInit("dummy"), 0);
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        m_Window = SDL_CreateWindow("", 0, 0, 1280, 800, 0);
        QVERIFY(m_Window != nullptr);
    }

    void init()
    {
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT); // the next motion is merged with those that wait
        s_Sent.clear();
        open("absolute");
    }

    void cleanupTestCase()
    {
        m_Input.reset();
        SDL_DestroyWindow(m_Window);
        SDL_VideoQuit();
    }

    void clickWithoutMotionSendsPositionFirst()
    {
        button(5000, true, 300, 140);
        button(5050, false, 300, 140);
        QCOMPARE(s_Sent, QStringList({ "at 300,100 of 1280x720", "press", "release" }));
    }

    void clickLongAfterMotionSendsPositionAgain()
    {
        move(5000, 300, 140);
        button(6000, true, 300, 140);
        QCOMPARE(s_Sent, QStringList({ "at 300,100 of 1280x720", "at 300,100 of 1280x720", "press" }));
    }

    void clickRightAfterMotionSendsNoSecondPosition()
    {
        move(5000, 300, 140);
        button(5010, true, 300, 140);
        QCOMPARE(s_Sent, QStringList({ "at 300,100 of 1280x720", "press" }));
    }

    void eventAfterMergedMotionsDoesNotCount()
    {
        SDL_Event motion = {}, other = {};
        motion.type = SDL_MOUSEMOTION;
        motion.motion.timestamp = 5001;
        motion.motion.x = 300;
        motion.motion.y = 140;
        other.type = SDL_USEREVENT;
        other.user.timestamp = 1;
        SDL_PeepEvents(&motion, 1, SDL_ADDEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT);
        SDL_PeepEvents(&other, 1, SDL_ADDEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT);
        move(5000, 200, 140);
        button(5010, true, 300, 140);
        QCOMPARE(s_Sent, QStringList({ "at 300,100 of 1280x720", "press" }));
    }

    void clickOnBlackBarSendsNothing()
    {
        button(5000, true, 300, 10);
        QCOMPARE(s_Sent, QStringList());
    }

    void scrollWithoutMotionSendsPositionOnce()
    {
        place(300, 140);
        scroll(5000);
        scroll(5010);
        QCOMPARE(s_Sent, QStringList({ "at 300,100 of 1280x720", "scroll", "scroll" }));
    }

    void relativeModeSendsNoPosition()
    {
        open("relative");
        button(5000, true, 300, 140);
        scroll(6000);
        QCOMPARE(s_Sent, QStringList({ "press", "scroll" }));
    }
};

REGISTER_TEST(TestMousePosition)
#include "tst_mouseposition.moc"
