import CoreAudio
import Foundation
let name = CommandLine.arguments[1]; let rate = Double(CommandLine.arguments[2])!
var addr = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDevices, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
var size: UInt32 = 0
AudioObjectGetPropertyDataSize(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size)
var ids = [AudioDeviceID](repeating: 0, count: Int(size) / MemoryLayout<AudioDeviceID>.size)
AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size, &ids)
for id in ids {
    var n: CFString = "" as CFString; var s = UInt32(MemoryLayout<CFString>.size)
    var a = AudioObjectPropertyAddress(mSelector: kAudioObjectPropertyName, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
    withUnsafeMutablePointer(to: &n) { _ = AudioObjectGetPropertyData(id, &a, 0, nil, &s, $0) }
    guard (n as String) == name else { continue }
    var r = rate
    var ra = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyNominalSampleRate, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
    let st = AudioObjectSetPropertyData(id, &ra, 0, nil, UInt32(MemoryLayout<Double>.size), &r)
    sleep(2)
    var now = 0.0; var ns = UInt32(MemoryLayout<Double>.size)
    AudioObjectGetPropertyData(id, &ra, 0, nil, &ns, &now)
    print("set status=\(st) nominal=\(now)"); exit(st == 0 && now == rate ? 0 : 1)
}
print("device not found"); exit(2)
