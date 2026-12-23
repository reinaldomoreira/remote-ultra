// The two ends of e2e-keyboard.mjs on macOS.
//   field <input source>: a text field in front; prints as JSON its text and the keys that are down
//   press <process id>: posts key events to that program alone. Reads lines:
//     focus | leave | keys as macOS key codes in hex: 38+ 0+ 0- 38-
import AppKit
import Carbon

func say(_ what: [String: Any]) {
  print(String(data: try! JSONSerialization.data(withJSONObject: what), encoding: .utf8)!)
  fflush(stdout)
}

class Field: NSObject, NSApplicationDelegate, NSTextViewDelegate {
  let window = NSWindow(contentRect: NSRect(x: 100, y: 100, width: 400, height: 200), styleMask: [.titled], backing: .buffered, defer: false)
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
    window.makeKeyAndOrderFront(nil)
    window.makeFirstResponder(view)
    NSApp.activate(ignoringOtherApps: true)
    Timer.scheduledTimer(withTimeInterval: 0.05, repeats: true) { _ in self.look() }
  }

  func look() {
    if !ready && NSApp.isActive && window.isKeyWindow {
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

func press(_ pid: pid_t) {
  let source = CGEventSource(stateID: .privateState)
  var held: [CGKeyCode] = []
  while let line = readLine() {
    if line == "leave" {
      // The client was never in front, because the host types there: give it the focus and take it away
      let field = NSWorkspace.shared.frontmostApplication
      NSRunningApplication(processIdentifier: pid)?.activate(options: [.activateIgnoringOtherApps])
      Thread.sleep(forTimeInterval: 1)
      print("in front: \(NSWorkspace.shared.frontmostApplication?.localizedName ?? "nothing")")
      field?.activate(options: [.activateIgnoringOtherApps])
      Thread.sleep(forTimeInterval: 1)
    } else if line != "focus" {
      for word in line.split(separator: " ") {
        let code = CGKeyCode(word.dropLast(), radix: 16)!
        let down = word.hasSuffix("+")
        let event = CGEvent(keyboardEventSource: source, virtualKey: code, keyDown: down)!
        if modifiers[code] != nil {
          held.removeAll { $0 == code }
          if down { held.append(code) }
          event.type = .flagsChanged
        }
        event.flags = CGEventFlags(rawValue: held.reduce(0) { $0 | modifiers[$1]! })
        event.postToPid(pid)
        Thread.sleep(forTimeInterval: 0.03)
      }
    }
    print("ok")
    fflush(stdout)
  }
}

switch CommandLine.arguments[1] {
case "press":
  press(pid_t(CommandLine.arguments[2])!)
default:
  let wanted = [kTISPropertyInputSourceID as String: CommandLine.arguments[2]] as CFDictionary
  guard let list = TISCreateInputSourceList(wanted, true)?.takeRetainedValue() as? [TISInputSource], let layout = list.first else {
    fatalError("no input source \(CommandLine.arguments[2])")
  }
  TISEnableInputSource(layout)
  let changed = TISSelectInputSource(layout)
  if changed != noErr { fatalError("could not select the input source: \(changed)") }
  let field = Field()
  NSApplication.shared.delegate = field
  NSApp.setActivationPolicy(.regular)
  NSApp.run()
}
