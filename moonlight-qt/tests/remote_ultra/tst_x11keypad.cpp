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

    void onlyTheDotOfAbnt2Changes_data()
    {
        QTest::addColumn<int>("source"); // the X11 event
        QTest::addColumn<int>("keyCode");
        QTest::addColumn<int>("scancode");
        QTest::addColumn<int>("result");

        QTest::newRow("dot down") << KeyPress << 129 << int(SDL_SCANCODE_KP_PERIOD) << int(SDL_SCANCODE_KP_COMMA);
        QTest::newRow("dot up") << KeyRelease << 129 << int(SDL_SCANCODE_KP_PERIOD) << int(SDL_SCANCODE_KP_COMMA);
        QTest::newRow("comma down") << KeyPress << 91 << int(SDL_SCANCODE_KP_PERIOD) << int(SDL_SCANCODE_KP_PERIOD);
        QTest::newRow("comma up") << KeyRelease << 91 << int(SDL_SCANCODE_KP_PERIOD) << int(SDL_SCANCODE_KP_PERIOD);
        QTest::newRow("another key") << KeyPress << 38 << int(SDL_SCANCODE_A) << int(SDL_SCANCODE_A);
        // SDL then releases every key by itself
        QTest::newRow("focus lost") << FocusOut << 129 << int(SDL_SCANCODE_KP_PERIOD) << int(SDL_SCANCODE_KP_PERIOD);
    }

    void onlyTheDotOfAbnt2Changes()
    {
        QFETCH(int, source);
        QFETCH(int, keyCode);
        QFETCH(int, scancode);
        QFETCH(int, result);

        SDL_SysWMmsg message = {};
        message.subsystem = SDL_SYSWM_X11;
        message.msg.x11.event.type = source;
        message.msg.x11.event.xkey.keycode = keyCode;
        SDL_Event event = {};
        event.type = SDL_SYSWMEVENT;
        event.syswm.msg = &message;
        SDL_PushEvent(&event);

        const bool down = source == KeyPress;
        event = {};
        event.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        event.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        event.key.keysym.scancode = SDL_Scancode(scancode);
        event.key.keysym.mod = KMOD_NUM;
        SDL_PushEvent(&event);

        SDL_Event queued[2] = {};
        QCOMPARE(SDL_PeepEvents(queued, 2, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT), 1);
        QCOMPARE(int(queued[0].type), int(down ? SDL_KEYDOWN : SDL_KEYUP));
        QCOMPARE(int(queued[0].key.keysym.scancode), result);
        QCOMPARE(int(queued[0].key.state), int(down ? SDL_PRESSED : SDL_RELEASED));
        QCOMPARE(int(queued[0].key.keysym.mod), int(KMOD_NUM));
    }
};

REGISTER_TEST(TestX11Keypad)
#include "tst_x11keypad.moc"

#endif
