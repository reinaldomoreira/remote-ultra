// The sound of a Mac, for e2e-microphone.mjs and e2e-windows-macos.mjs:
//   tone <device>              makes the device the default input and plays 400 Hz on all its channels, until it is stopped
//   record <device> <seconds>  writes what the device carries, as 16-bit samples of all its channels at 48 kHz
//   play                       plays 400 Hz on the default output, until it is stopped
//   hear <pid> <seconds>       like `record`, but only what one program plays, in two channels
//   recorders                  prints the process ids of the programs that record right now
import CoreAudio
import Foundation

let system = AudioObjectID(kAudioObjectSystemObject)

func property(_ selector: AudioObjectPropertySelector) -> AudioObjectPropertyAddress {
  AudioObjectPropertyAddress(mSelector: selector, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
}

func values<T>(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector, _: T.Type) -> [T] {
  var address = property(selector)
  var size: UInt32 = 0
  guard AudioObjectGetPropertyDataSize(object, &address, 0, nil, &size) == noErr else { return [] }
  return [T](unsafeUninitializedCapacity: Int(size) / MemoryLayout<T>.stride) { buffer, count in
    if let start = buffer.baseAddress, AudioObjectGetPropertyData(object, &address, 0, nil, &size, start) == noErr {
      count = Int(size) / MemoryLayout<T>.stride
    }
  }
}

func check(_ status: OSStatus, _ step: String) {
  if status != noErr {
    fputs("\(step): error \(status)\n", stderr)
    exit(1)
  }
}

func device(_ name: String) -> AudioObjectID {
  for device in values(system, kAudioHardwarePropertyDevices, AudioObjectID.self) {
    var address = property(kAudioObjectPropertyName)
    var text: Unmanaged<CFString>?
    var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
    if AudioObjectGetPropertyData(device, &address, 0, nil, &size, &text) == noErr, let found = text?.takeRetainedValue(), found as String == name {
      return device
    }
  }
  fputs("no device \(name)\n", stderr)
  exit(1)
}

func run(_ device: AudioObjectID, _ block: @escaping AudioDeviceIOBlock) -> AudioDeviceIOProcID? {
  var id: AudioDeviceIOProcID?
  check(AudioDeviceCreateIOProcIDWithBlock(&id, device, nil, block), "open the device")
  check(AudioDeviceStart(device, id), "start the device")
  return id
}

func playTone(_ device: AudioObjectID) -> Never {
  let wave = (0..<120).map { Float(0.5 * sin(2 * Double.pi * Double($0) / 120)) } // one period
  var position = 0
  _ = run(device) { _, _, _, output, _ in
    for buffer in UnsafeMutableAudioBufferListPointer(output) {
      guard let samples = buffer.mData?.assumingMemoryBound(to: Float.self) else { continue }
      let channels = Int(buffer.mNumberChannels)
      let frames = Int(buffer.mDataByteSize) / MemoryLayout<Float>.size / channels
      for i in 0..<frames * channels { samples[i] = wave[(position + i / channels) % wave.count] }
      position = (position + frames) % wave.count
    }
  }
  dispatchMain()
}

func record(_ source: AudioObjectID, _ seconds: String) {
  var recorded: [Int16] = []
  recorded.reserveCapacity(1 << 25) // no allocation while the device waits
  let id = run(source) { _, input, _, _, _ in
    for buffer in UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: input)) {
      guard let samples = buffer.mData?.assumingMemoryBound(to: Float.self) else { continue }
      for i in 0..<Int(buffer.mDataByteSize) / MemoryLayout<Float>.size { recorded.append(Int16(max(-1, min(1, samples[i])) * 32767)) }
    }
  }
  Thread.sleep(forTimeInterval: Double(seconds)!)
  check(AudioDeviceStop(source, id), "stop the device")
  recorded.withUnsafeBytes { FileHandle.standardOutput.write(Data($0)) }
}

// A device that carries what a program plays. macOS removes it when this process ends
func output(of pid: pid_t) -> AudioObjectID {
  guard let process = values(system, kAudioHardwarePropertyProcessObjectList, AudioObjectID.self).first(where: { values($0, kAudioProcessPropertyPID, pid_t.self) == [pid] }) else {
    fputs("the program \(pid) has no sound\n", stderr)
    exit(1)
  }
  let description = CATapDescription(stereoMixdownOfProcesses: [process])
  description.isPrivate = true
  var tap = AudioObjectID()
  check(AudioHardwareCreateProcessTap(description, &tap), "listen to the program")
  var device = AudioObjectID()
  check(AudioHardwareCreateAggregateDevice([
    kAudioAggregateDeviceNameKey: "remote-ultra-hear", kAudioAggregateDeviceUIDKey: UUID().uuidString, kAudioAggregateDeviceIsPrivateKey: true,
    kAudioAggregateDeviceTapListKey: [[kAudioSubTapUIDKey: description.uuid.uuidString]],
  ] as [String: Any] as CFDictionary, &device), "make a device of it")
  var address = property(kAudioDevicePropertyNominalSampleRate)
  var rate = 48000.0
  check(AudioObjectSetPropertyData(device, &address, 0, nil, UInt32(MemoryLayout<Double>.size), &rate), "set its rate")
  return device
}

let arguments = CommandLine.arguments
switch arguments[1] {
case "tone":
  var input = device(arguments[2])
  var address = property(kAudioHardwarePropertyDefaultInputDevice)
  check(AudioObjectSetPropertyData(system, &address, 0, nil, UInt32(MemoryLayout<AudioObjectID>.size), &input), "set the default input")
  playTone(input)
case "play": playTone(values(system, kAudioHardwarePropertyDefaultOutputDevice, AudioObjectID.self)[0])
case "record": record(device(arguments[2]), arguments[3])
case "hear": record(output(of: pid_t(arguments[2])!), arguments[3])
default:
  for process in values(system, kAudioHardwarePropertyProcessObjectList, AudioObjectID.self)
  where values(process, kAudioProcessPropertyIsRunningInput, UInt32.self) == [1] {
    for pid in values(process, kAudioProcessPropertyPID, pid_t.self) { print(pid) }
  }
}
