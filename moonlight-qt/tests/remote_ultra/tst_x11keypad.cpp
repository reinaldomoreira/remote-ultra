#include "runner.h"

#ifdef HAS_X11

#include "remote_ultra/x11keypad.h"

#include "SDL_compat.h"

#include <SDL_syswm.h> // last: X11's macros break Qt's headers

class TestX11Keypad : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCOMPARE(SDL_InitSubSystem(SDL_INIT_EVENTS), 0);
        SDL_SetEventFilter(X11Keypad::filter, nullptr);
        SDL_EventState(SDL_SYSWMEVENT, SDL_ENABLE);
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    }

    void cleanupTestCase()
    {
        SDL_EventState(SDL_SYSWMEVENT, SDL_DISABLE);
        SDL_SetEventFilter(nullptr, nullptr);
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }

    void pressAndReleaseKeepTheSameKey_data()
    {
        QTest::addColumn<int>("keyCode"); // of X11
        QTest::addColumn<int>("scancode");
        QTest::addColumn<int>("releasedBy"); // the X11 event
        QTest::addColumn<int>("releasedKeyCode");
        QTest::addColumn<int>("result");

        QTest::newRow("dot") << 129 << int(SDL_SCANCODE_KP_PERIOD) << KeyRelease << 129 << int(SDL_SCANCODE_KP_COMMA);
        QTest::newRow("comma") << 91 << int(SDL_SCANCODE_KP_PERIOD) << KeyRelease << 91 << int(SDL_SCANCODE_KP_PERIOD);
        QTest::newRow("another key") << 38 << int(SDL_SCANCODE_A) << KeyRelease << 38 << int(SDL_SCANCODE_A);
        // SDL reports the first release of the two
        QTest::newRow("dot, then comma") << 129 << int(SDL_SCANCODE_KP_PERIOD) << KeyRelease << 91 << int(SDL_SCANCODE_KP_COMMA);
        QTest::newRow("comma, then dot") << 91 << int(SDL_SCANCODE_KP_PERIOD) << KeyRelease << 129 << int(SDL_SCANCODE_KP_PERIOD);
        // SDL then releases every key by itself
        QTest::newRow("dot, then focus lost") << 129 << int(SDL_SCANCODE_KP_PERIOD) << FocusOut << 0 << int(SDL_SCANCODE_KP_COMMA);
    }

    void pressAndReleaseKeepTheSameKey()
    {
        QFETCH(int, keyCode);
        QFETCH(int, scancode);
        QFETCH(int, releasedBy);
        QFETCH(int, releasedKeyCode);
        QFETCH(int, result);

        push(KeyPress, keyCode, SDL_KEYDOWN, scancode);
        push(releasedBy, releasedKeyCode, SDL_KEYUP, scancode);

        SDL_Event queued[3] = {};
        QCOMPARE(SDL_PeepEvents(queued, 3, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT), 2);
        QCOMPARE(int(queued[0].type), int(SDL_KEYDOWN));
        QCOMPARE(int(queued[0].key.keysym.scancode), result);
        QCOMPARE(int(queued[1].type), int(SDL_KEYUP));
        QCOMPARE(int(queued[1].key.keysym.scancode), result);
    }

private:
    static void push(int source, int keyCode, Uint32 type, int scancode)
    {
        SDL_SysWMmsg message = {};
        message.subsystem = SDL_SYSWM_X11;
        message.msg.x11.event.type = source;
        message.msg.x11.event.xkey.keycode = keyCode;
        SDL_Event event = {};
        event.type = SDL_SYSWMEVENT;
        event.syswm.msg = &message;
        SDL_PushEvent(&event);

        event = {};
        event.type = type;
        event.key.state = type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
        event.key.keysym.scancode = SDL_Scancode(scancode);
        SDL_PushEvent(&event);
    }
};

REGISTER_TEST(TestX11Keypad)
#include "tst_x11keypad.moc"

#endif
