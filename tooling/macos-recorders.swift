// Prints the process ids of the programs that record sound right now.
import CoreAudio

func values<T>(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector, _ zero: T) -> [T] {
  var address = AudioObjectPropertyAddress(mSelector: selector, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
  var size: UInt32 = 0
  AudioObjectGetPropertyDataSize(object, &address, 0, nil, &size)
  var list = [T](repeating: zero, count: Int(size) / MemoryLayout<T>.size)
  guard size > 0, list.withUnsafeMutableBytes({ AudioObjectGetPropertyData(object, &address, 0, nil, &size, $0.baseAddress!) }) == noErr else { return [] }
  return list
}

for process in values(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyProcessObjectList, AudioObjectID(0))
where values(process, kAudioProcessPropertyIsRunningInput, UInt32(0)).first == 1 {
  print(values(process, kAudioProcessPropertyPID, pid_t(0)).first ?? 0)
}
