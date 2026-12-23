# A text field for e2e-keyboard.mjs: prints as JSON its text and the keys that are down.
import json

import gi

gi.require_version('Gtk', '4.0')
from gi.repository import Gdk, Gtk  # noqa: E402

down = {}


def say(**what):
    print(json.dumps(what), flush=True)


def key(_controller, name, code, _state, pressed):
    if pressed:
        down[code] = Gdk.keyval_name(name)
    else:
        down.pop(code, None)
    say(key=Gdk.keyval_name(name), pressed=pressed, held=' '.join(down.values()))
    return False


def start(app):
    view = Gtk.TextView()
    text = view.get_buffer()
    text.connect('changed', lambda _: say(text=text.get_text(*text.get_bounds(), True)))
    keys = Gtk.EventControllerKey(propagation_phase=Gtk.PropagationPhase.CAPTURE)
    keys.connect('key-pressed', key, True)
    keys.connect('key-released', key, False)
    window = Gtk.ApplicationWindow(application=app, child=view)
    window.add_controller(keys)
    window.connect('notify::is-active', lambda *_: say(ready=window.is_active()))
    window.present()
    view.grab_focus()


app = Gtk.Application()
app.connect('activate', start)
app.run()
