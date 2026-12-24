#include "runner.h"

#ifdef HAS_X11

#include "remote_ultra/x11keypad.h"

#include "SDL_compat.h"

#include <SDL_syswm.h> // last: X11's macros break Qt's headers
#include <X11/extensions/XInput2.h>

namespace {
enum Device { Mouse = 4, CommonPointer = 2 };

// A button event of X11 and the one that SDL makes of it
struct Click {
    Device device;
    int source;
    Time time;
    Uint32 type;
};
}
Q_DECLARE_METATYPE(QList<Click>)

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

    // A mouse button must reach the host as often as it was pressed
    void aRepeatedClickIsDropped_data()
    {
        QTest::addColumn<QList<Click>>("clicks");
        QTest::addColumn<QList<int>>("passed"); // which of them

        const Uint32 down = SDL_MOUSEBUTTONDOWN, up = SDL_MOUSEBUTTONUP;
        const int press = XI_ButtonPress, release = XI_ButtonRelease;
        const Time start = 5000000, month = 2592000000;

        QTest::newRow("shorter than the window manager's answer")
            << QList<Click> { { Mouse, press, start, down }, { Mouse, release, start + 60, up },
                              { CommonPointer, press, start, down }, { CommonPointer, release, start + 60, up } }
            << QList<int> { 0, 1 };
        QTest::newRow("double click")
            << QList<Click> { { Mouse, press, start, down }, { Mouse, release, start + 1, up },
                              { CommonPointer, press, start, down }, { CommonPointer, release, start + 1, up },
                              { Mouse, press, start + 2, down }, { Mouse, release, start + 3, up },
                              { CommonPointer, press, start + 2, down }, { CommonPointer, release, start + 3, up } }
            << QList<int> { 0, 1, 4, 5 };
        QTest::newRow("double click, both before the answer")
            << QList<Click> { { Mouse, press, start, down }, { Mouse, release, start + 40, up },
                              { Mouse, press, start + 80, down }, { Mouse, release, start + 120, up },
                              { CommonPointer, press, start, down }, { CommonPointer, release, start + 40, up },
                              { CommonPointer, press, start + 80, down }, { CommonPointer, release, start + 120, up } }
            << QList<int> { 0, 1, 2, 3 };
        // A press that passed without its release would stay held on the host
        QTest::newRow("a window manager that hung for a minute")
            << QList<Click> { { Mouse, press, start, down }, { Mouse, release, start + 3000, up },
                              { Mouse, press, start + 60000, down }, { Mouse, release, start + 60001, up },
                              { CommonPointer, press, start, down }, { CommonPointer, release, start + 3000, up },
                              { CommonPointer, press, start + 60000, down }, { CommonPointer, release, start + 60001, up } }
            << QList<int> { 0, 1, 2, 3 };
        // SDL ignores the mouse itself outside the window that has the pointer
        QTest::newRow("only from the common pointer")
            << QList<Click> { { Mouse, press, start, down }, { Mouse, release, start + 1, up },
                              { CommonPointer, press, start + 500, down }, { CommonPointer, release, start + 501, up } }
            << QList<int> { 0, 1, 2, 3 };
        QTest::newRow("released by SDL when the pointer leaves")
            << QList<Click> { { Mouse, press, start, down }, { CommonPointer, press, start, down },
                              { CommonPointer, LeaveNotify, start, up } }
            << QList<int> { 0, 2 };
        QTest::newRow("X11's clock starts again")
            << QList<Click> { { Mouse, press, 0xFFFFFFFF, down }, { Mouse, release, 5, up },
                              { CommonPointer, press, 0xFFFFFFFF, down }, { CommonPointer, release, 5, up },
                              { CommonPointer, press, month, down }, { CommonPointer, release, month + 1, up } }
            << QList<int> { 0, 1, 4, 5 };
    }

    void aRepeatedClickIsDropped()
    {
        QFETCH(QList<Click>, clicks);
        QFETCH(QList<int>, passed);

        for (int i = 0; i < clicks.size(); i++) {
            const Click& click = clicks[i];
            XIDeviceEvent device = {};
            device.evtype = click.source;
            device.time = click.time;
            device.deviceid = click.device;
            device.sourceid = Mouse;
            XEvent source = {};
            source.type = LeaveNotify;
            if (click.source != LeaveNotify) {
                source.xcookie.type = GenericEvent;
                source.xcookie.evtype = click.source;
                source.xcookie.data = &device;
            }
            pushSource(source);

            SDL_Event event = {};
            event.type = click.type;
            event.button.button = SDL_BUTTON_LEFT;
            event.button.x = i; // to tell them apart
            SDL_PushEvent(&event);
        }

        QList<int> found;
        for (SDL_Event event; SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT) > 0;) {
            found.append(event.button.x);
        }
        QCOMPARE(found, passed);
    }

private:
    static void pushSource(const XEvent& source)
    {
        SDL_SysWMmsg message = {};
        message.subsystem = SDL_SYSWM_X11;
        message.msg.x11.event = source;
        SDL_Event event = {};
        event.type = SDL_SYSWMEVENT;
        event.syswm.msg = &message;
        SDL_PushEvent(&event);
    }

    static void push(int source, int keyCode, Uint32 type, int scancode)
    {
        XEvent key = {};
        key.xkey.type = source;
        key.xkey.keycode = keyCode;
        pushSource(key);

        SDL_Event event = {};
        event.type = type;
        event.key.state = type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
        event.key.keysym.scancode = SDL_Scancode(scancode);
        SDL_PushEvent(&event);
    }
};

REGISTER_TEST(TestX11Keypad)
#include "tst_x11keypad.moc"

#endif
