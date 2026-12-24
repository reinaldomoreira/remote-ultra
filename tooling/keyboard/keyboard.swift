// The two ends of e2e-keyboard.mjs and e2e-windows-macos.mjs on macOS.
//   field <input source> <process id>: takes the keys and the mouse that the program posts before any app gets them. Prints
//     as JSON what the keys type with that layout, with shortcuts as <cmd c>, the keys that are down, and each mouse event
//   press <process id>: presses keys as a keyboard does, with that program in front. Reads lines:
//     front | click <x> <y> | leave | layout <input source> | keys as macOS key codes in hex: 38+ 0+ 0- 38-
import AppKit
import Carbon

let modifiers: [CGKeyCode: UInt64] = [ // generic and sided flags
  0x38: 0x20002, 0x3b: 0x40001, 0x3e: 0x42000, 0x3a: 0x80020, 0x3d: 0x80040, 0x37: 0x100008,
]

func inputSource(_ id: String) -> TISInputSource {
  let wanted = [kTISPropertyInputSourceID as String: id] as CFDictionary
  guard let list = TISCreateInputSourceList(wanted, true)?.takeRetainedValue() as? [TISInputSource], let layout = list.first else {
    fatalError("no input source \(id)")
  }
  return layout
}

func say(_ what: [String: Any]) {
  print(String(data: try! JSONSerialization.data(withJSONObject: what), encoding: .utf8)!)
  fflush(stdout)
}

// Globals: the callback of an event tap can't capture anything
var layout = Data()
var program: Int64 = 0
var dead: UInt32 = 0
var text = ""
var held = Set<CGKeyCode>()

func characters(_ event: CGEvent, _ code: CGKeyCode, _ flags: CGEventFlags) -> String {
  let state = (flags.contains(.maskShift) ? shiftKey : 0) | (flags.contains(.maskAlternate) ? optionKey : 0)
  var length = 0
  var typed = [UniChar](repeating: 0, count: 8)
  layout.withUnsafeBytes {
    _ = UCKeyTranslate($0.bindMemory(to: UCKeyboardLayout.self).baseAddress!, code, UInt16(kUCKeyActionDown), UInt32(state >> 8),
      UInt32(event.getIntegerValueField(.keyboardEventKeyboardType)), 0, &dead, 8, &length, &typed)
  }
  return String(utf16CodeUnits: typed, count: length)
}

let mouse: [CGEventType: String] = [.mouseMoved: "move", .leftMouseDragged: "move", .leftMouseDown: "down", .leftMouseUp: "up"]

func take(_ type: CGEventType, _ event: CGEvent) {
  if let kind = mouse[type] {
    say(["mouse": kind, "x": event.location.x, "y": event.location.y])
    return
  }
  let code = CGKeyCode(event.getIntegerValueField(.keyboardEventKeycode))
  let flags = event.flags
  let down = type == .flagsChanged ? flags.rawValue & (modifiers[code] ?? 0) & 0x1f0000 != 0 : type == .keyDown
  if down { held.insert(code) } else { held.remove(code) }
  if type == .keyDown {
    var length = 0
    var given = [UniChar](repeating: 0, count: 64)
    event.keyboardGetUnicodeString(maxStringLength: 64, actualStringLength: &length, unicodeString: &given)
    let string = String(utf16CodeUnits: given, count: length)
    if flags.contains(.maskCommand) || flags.contains(.maskControl) {
      text += "<\(flags.contains(.maskCommand) ? "cmd" : "ctrl") \(characters(event, code, []))>"
    } else if code == 0 && string.lowercased() != "a" {
      text += string // the host sends text as the characters of key 0
    } else {
      text += characters(event, code, flags)
    }
  }
  say(["text": text, "held": held.map { String($0, radix: 16) }.sorted().joined(separator: " ")])
}

func field(_ id: String, of pid: Int64) {
  layout = Unmanaged<CFData>.fromOpaque(TISGetInputSourceProperty(inputSource(id), kTISPropertyUnicodeKeyLayoutData)!).takeUnretainedValue() as Data
  program = pid
  let kinds: [CGEventType] = [.keyDown, .keyUp, .flagsChanged] + mouse.keys
  let tap = CGEvent.tapCreate(tap: .cgSessionEventTap, place: .headInsertEventTap, options: .defaultTap,
    eventsOfInterest: kinds.reduce(0) { $0 | 1 << $1.rawValue }, callback: { _, type, event, _ in
      if event.getIntegerValueField(.eventSourceUnixProcessID) != program { return Unmanaged.passUnretained(event) }
      take(type, event)
      return nil
    }, userInfo: nil)
  guard let tap else { fatalError("macOS does not let this program take keys") }
  CFRunLoopAddSource(CFRunLoopGetCurrent(), CFMachPortCreateRunLoopSource(nil, tap, 0), .commonModes)
  say(["ready": true])
  CFRunLoopRun()
}

func front(_ app: NSRunningApplication?) {
  app?.activate(options: [.activateIgnoringOtherApps])
  RunLoop.current.run(until: Date(timeIntervalSinceNow: 1)) // it also learns there which app is in front
  if NSWorkspace.shared.frontmostApplication != app {
    print("in front is \(NSWorkspace.shared.frontmostApplication?.localizedName ?? "nothing"), not \(app?.localizedName ?? "nothing")")
  }
}

func click(_ point: CGPoint) {
  for kind in [CGEventType.mouseMoved, .leftMouseDown, .leftMouseUp] {
    CGEvent(mouseEventSource: nil, mouseType: kind, mouseCursorPosition: point, mouseButton: .left)!.post(tap: .cghidEventTap)
    Thread.sleep(forTimeInterval: 0.2)
  }
}

// In the program's window, which makes the client capture the system's keys. Low in it: the prompts of macOS, such as the
// one for the host's sound, lie over its middle
func click(_ pid: pid_t) {
  let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as! [[String: Any]]
  guard let window = windows.first(where: { $0[kCGWindowOwnerPID as String] as? pid_t == pid && $0[kCGWindowLayer as String] as? Int == 0 }),
    let area = CGRect(dictionaryRepresentation: window[kCGWindowBounds as String] as! CFDictionary) else { fatalError("the program has no window") }
  click(CGPoint(x: area.midX, y: area.maxY - 40))
}

func press(into pid: pid_t) {
  let source = CGEventSource(stateID: .hidSystemState)
  var held: [CGKeyCode] = []
  while let line = readLine() {
    let words = line.split(separator: " ")
    switch words[0] {
    case "front":
      front(NSRunningApplication(processIdentifier: pid))
      click(pid)
    case "click": click(CGPoint(x: Double(words[1])!, y: Double(words[2])!))
    case "leave": front(NSRunningApplication.runningApplications(withBundleIdentifier: "com.apple.finder").first)
    case "layout":
      let layout = inputSource(String(words[1]))
      TISEnableInputSource(layout)
      let result = TISSelectInputSource(layout)
      if result != noErr { fatalError("could not select the input source: \(result)") }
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
        event.post(tap: .cghidEventTap)
        Thread.sleep(forTimeInterval: 0.03)
      }
    }
    print("ok")
    fflush(stdout)
  }
}

let arguments = CommandLine.arguments
if arguments[1] == "field" { field(arguments[2], of: Int64(arguments[3])!) } else { press(into: pid_t(arguments[2])!) }
