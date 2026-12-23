// The programs that record sound right now: a line for each device they record from, with the process id first.
import CoreAudio

func values<T>(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector, scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal, _ empty: T) -> [T] {
  var address = AudioObjectPropertyAddress(mSelector: selector, mScope: scope, mElement: kAudioObjectPropertyElementMain)
  var size: UInt32 = 0
  guard AudioObjectGetPropertyDataSize(object, &address, 0, nil, &size) == noErr else { return [] }
  var list = [T](repeating: empty, count: Int(size) / MemoryLayout<T>.size)
  guard AudioObjectGetPropertyData(object, &address, 0, nil, &size, &list) == noErr else { return [] }
  return list
}

for process in values(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyProcessObjectList, AudioObjectID(0))
where values(process, kAudioProcessPropertyIsRunningInput, UInt32(0)).first == 1 {
  let pid = values(process, kAudioProcessPropertyPID, pid_t(0)).first ?? 0
  for device in values(process, kAudioProcessPropertyDevices, scope: kAudioObjectPropertyScopeInput, AudioObjectID(0)) {
    let none: Unmanaged<CFString>? = nil
    let name = values(device, kAudioObjectPropertyName, none).first??.takeRetainedValue()
    print(pid, name ?? "?" as CFString)
  }
}
