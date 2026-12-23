// The two ends of e2e-keyboard.mjs on macOS.
//   field <input source>: a text field in front; prints as JSON its text and the keys that are down
//   post <process id>: posts key events to that program alone
//   press <process id>: presses keys as a keyboard does
//     Both read lines: layout <input source> | keys as macOS key codes in hex: 38+ 0+ 0- 38-
//     and `press` also: front | leave
import AppKit
import Carbon

func say(_ what: [String: Any]) {
  print(String(data: try! JSONSerialization.data(withJSONObject: what), encoding: .utf8)!)
  fflush(stdout)
}

class Field: NSObject, NSApplicationDelegate, NSTextViewDelegate {
  // Takes the keys without making the program in front inactive: a client in the background would send none
  let window = NSPanel(contentRect: NSRect(x: 100, y: 100, width: 400, height: 200), styleMask: [.titled, .nonactivatingPanel], backing: .buffered, defer: false)
  let view = NSTextView(frame: NSRect(x: 0, y: 0, width: 400, height: 200))
  var held = ""
  var ready = false

  func applicationDidFinishLaunching(_: Notification) {
    // The shortcuts of the Edit menu, as every app has them
    let edit = NSMenu(title: "Edit")
    edit.addItem(withTitle: "Undo", action: Selector(("undo:")), keyEquivalent: "z")
    edit.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
    edit.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
    edit.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
    let bar = NSMenu()
    for menu in [NSMenu(title: "Field"), edit] {
      let item = NSMenuItem()
      item.submenu = menu
      bar.addItem(item)
    }
    NSApp.mainMenu = bar

    view.allowsUndo = true
    view.isRichText = false
    view.isAutomaticQuoteSubstitutionEnabled = false
    view.isAutomaticTextReplacementEnabled = false
    view.isAutomaticSpellingCorrectionEnabled = false
    view.delegate = self
    window.contentView = view
    window.level = .floating
    window.hidesOnDeactivate = false
    window.makeKeyAndOrderFront(nil)
    window.makeFirstResponder(view)
    Timer.scheduledTimer(withTimeInterval: 0.05, repeats: true) { _ in self.look() }
  }

  func look() {
    if !ready && window.isKeyWindow {
      ready = true
      say(["ready": true])
    }
    let flags = CGEventSource.flagsState(.combinedSessionState).intersection([.maskShift, .maskControl, .maskAlternate, .maskCommand])
    var down = (0..<128).filter { CGEventSource.keyState(.combinedSessionState, key: CGKeyCode($0)) }.map { String($0, radix: 16) }
    if !flags.isEmpty { down.append("flags \(String(flags.rawValue, radix: 16))") }
    let now = down.joined(separator: " ")
    if now != held {
      held = now
      say(["held": held])
    }
  }

  func textDidChange(_: Notification) {
    if !view.hasMarkedText() { say(["text": view.string]) }
  }
}

let modifiers: [CGKeyCode: UInt64] = [ // generic and sided flags
  0x38: 0x20002, 0x3b: 0x40001, 0x3e: 0x42000, 0x3a: 0x80020, 0x3d: 0x80040, 0x37: 0x100008,
]

func select(_ id: String) {
  let wanted = [kTISPropertyInputSourceID as String: id] as CFDictionary
  guard let list = TISCreateInputSourceList(wanted, true)?.takeRetainedValue() as? [TISInputSource], let layout = list.first else {
    fatalError("no input source \(id)")
  }
  TISEnableInputSource(layout)
  let result = TISSelectInputSource(layout)
  if result != noErr { fatalError("could not select the input source: \(result)") }
}

func front(_ app: NSRunningApplication?) {
  app?.activate(options: [.activateIgnoringOtherApps])
  RunLoop.current.run(until: Date(timeIntervalSinceNow: 1)) // it also learns there which app is in front
  if NSWorkspace.shared.frontmostApplication != app {
    print("in front is \(NSWorkspace.shared.frontmostApplication?.localizedName ?? "nothing"), not \(app?.localizedName ?? "nothing")")
  }
}

func type(into pid: pid_t, alone: Bool) {
  front(NSRunningApplication(processIdentifier: pid))
  let source = CGEventSource(stateID: alone ? .privateState : .hidSystemState)
  var held: [CGKeyCode] = []
  while let line = readLine() {
    let words = line.split(separator: " ")
    switch words[0] {
    case "front": front(NSRunningApplication(processIdentifier: pid))
    case "leave": front(NSRunningApplication.runningApplications(withBundleIdentifier: "com.apple.finder").first)
    case "layout": select(String(words[1]))
    default:
      for word in words {
        let code = CGKeyCode(word.dropLast(), radix: 16)!
        let down = word.hasSuffix("+")
        let event = CGEvent(keyboardEventSource: source, virtualKey: code, keyDown: down)!
        if modifiers[code] != nil {
          held.removeAll { $0 == code }
          if down { held.append(code) }
          event.type = .flagsChanged
        }
        event.flags = CGEventFlags(rawValue: held.reduce(0) { $0 | modifiers[$1]! })
        if alone { event.postToPid(pid) } else { event.post(tap: .cghidEventTap) }
        Thread.sleep(forTimeInterval: 0.03)
      }
    }
    print("ok")
    fflush(stdout)
  }
}

switch CommandLine.arguments[1] {
case "field":
  select(CommandLine.arguments[2])
  let field = Field()
  NSApplication.shared.delegate = field
  NSApp.setActivationPolicy(.accessory)
  NSApp.run()
default:
  type(into: pid_t(CommandLine.arguments[2])!, alone: CommandLine.arguments[1] == "post")
}
