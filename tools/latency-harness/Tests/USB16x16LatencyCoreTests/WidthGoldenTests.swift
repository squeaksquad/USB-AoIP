import CoreAudio
import CryptoKit
import Foundation
import Testing
@testable import USB16x16LatencyCore

// `continuous`, `bitexact` and `hostgain` at 16 or 32 channels (2026-12-11).
// The pins were recorded from the 16-channel-only code at 598a008e, before the
// width became a parameter: the output buffers of the three IOProcs and the JSON
// of a `continuous` report with one event must stay byte for byte at 16.

private func hash(_ data: Data) -> String { SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined() }
private func hash(_ floats: [Float]) -> String { hash(floats.withUnsafeBytes { Data($0) }) }
private func json<T: Encodable>(_ value: T) throws -> Data {
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.prettyPrinted, .sortedKeys, .withoutEscapingSlashes]
    return try encoder.encode(value)
}

/// Runs `callbacks` IOProc calls of `frames` frames at `width`; returns every output buffer, concatenated.
private func drive(width: Int, callbacks: Int, frames: Int = 64, input: (Int, Int) -> Float,
                   process: (UnsafeMutablePointer<AudioBufferList>, UnsafeMutablePointer<AudioBufferList>, Double) -> Void) -> [Float] {
    var all: [Float] = []
    for n in 0..<callbacks {
        var ins = (0..<(frames * width)).map { input(n * frames + $0 / width, $0 % width) }
        var outs = [Float](repeating: 0, count: frames * width)
        ins.withUnsafeMutableBytes { inBytes in
            outs.withUnsafeMutableBytes { outBytes in
                var i = AudioBufferList(mNumberBuffers: 1, mBuffers: AudioBuffer(
                    mNumberChannels: UInt32(width), mDataByteSize: UInt32(inBytes.count), mData: inBytes.baseAddress))
                var o = AudioBufferList(mNumberBuffers: 1, mBuffers: AudioBuffer(
                    mNumberChannels: UInt32(width), mDataByteSize: UInt32(outBytes.count), mData: outBytes.baseAddress))
                process(&i, &o, Double(n * frames))
            }
        }
        all += outs
    }
    return all
}

private func column(_ samples: [Float], width: Int, _ channel: Int) -> [Float] {
    stride(from: channel, to: samples.count, by: width).map { samples[$0] }
}

/// Input with a seven-frame zero run on channel `hole` (zero-based), signal elsewhere.
private func soakInput(hole: Int) -> (Int, Int) -> Float {
    { f, c in c == hole && (70..<77).contains(f) ? 0 : Float(c % 16 + 1) / 100 + Float(f % 7) / 1000 + Float(c / 16) / 1000 }
}

private func continuousRun(width: Int, hole: Int = 3) -> (ContinuousState, [Float]) {
    let state = ContinuousState(seconds: 5, amplitude: 0.1, width: width)
    state.inputFrames = 96_000
    let out = drive(width: width, callbacks: 4, input: soakInput(hole: hole)) { state.process($0, 1000 + $2, $1, 5000 + $2) }
    return (state, out)
}

private func bitExactRun(width: Int, input: (Int, Int) -> Float = { _, _ in 0 }) -> (BitExactState, [Float]) {
    let state = BitExactState(seconds: 5, gain: .unity, width: width)
    let out = drive(width: width, callbacks: 4, input: input) { state.process($0, $2, $1, $2) }
    return (state, out)
}

@Test func sixteenChannelOutputAndReportsAreTheRecordedOnes() throws {
    let (cont, contOut) = continuousRun(width: 16)
    #expect(hash(contOut) == "29465a3434c6908bdc657648cb0a1d92acb6e152901bc0af148e63ff45844283")
    #expect(hash(try json(cont.eventCapture.report())) == "7be4ad5bd002c1d6268693d554795aac67733e68b0b3eef9ecbeaf7ca712d138")
    #expect(hash(try json(cont.channels)) == "21dbeadb3c5af02cd4e5320d1256ca23b86259a1ded268dcc5f72d8832965d0e")
    let (bit, bitOut) = bitExactRun(width: 16)
    #expect(hash(bitOut) == "1d2cf27c813b0ead87a634e3d52e98b521f3752d8944e9ff0175207c364792ca")
    #expect(hash(try json(bit.channels)) == "f663aa700857938c372e27c5fa159de8baca54b47f1a367a3d65cfe826bd0f18")
    let hg = HostGainState(stepFrames: 64)
    let hgOut = drive(width: 16, callbacks: 5, input: { _, _ in 0.25 }) { i, o, _ in hg.process(i, o) }
    #expect(hash(hgOut) == "45a968569c7f01b63f4d5ee2a291c5ac1275bfdbef49a74058f4c510fc47d925")
    #expect(hash(hg.readings.flatMap { $0 }) == "3afc4fbc010479ae0531a90bf4c473ddfe72fcccce7645874ccd36720947c336")
    #expect(hg.steady.allSatisfy { $0.count == 16 })
    // The 16-channel event report has no width keys.
    let text = String(decoding: try json(cont.eventCapture.report()), as: UTF8.self)
    #expect(!text.contains("channelCount") && !text.contains("stimulusSeedHigh"))
}

@Test func continuousAt32KeepsChannels1To16AndGives17To32TheirOwnStimulus() throws {
    let (_, out16) = continuousRun(width: 16)
    let (state, out32) = continuousRun(width: 32)
    for c in 0..<16 { #expect(column(out32, width: 32, c) == column(out16, width: 16, c)) }
    let high = (16..<32).map { column(out32, width: 32, $0) }
    #expect(high.allSatisfy { col in col.allSatisfy { $0 != 0 && abs($0) <= 0.1 } })
    #expect(Set(high.map { hash($0) }).count == 16)
    let all = (0..<32).map { hash(column(out32, width: 32, $0)) }
    #expect(Set(all).count == 32)
    #expect(state.channels.count == 32 && state.channels.allSatisfy { $0.samples == 256 })
    let report = state.eventCapture.report()
    #expect(report.channelCount == 32 && report.stimulusSeedHigh == ContinuousEventCapture.stimulusSeedHigh)
    let event = try #require(report.events.first)
    #expect(event.channel == 4 && event.zeroFrames == 7)
    #expect(event.frames.allSatisfy { $0.sampleBits.count == 32 && $0.samples.count == 32 })
}

@Test func continuousAt32RecordsAHoleOnAnUpperChannel() throws {
    let (state, _) = continuousRun(width: 32, hole: 25)
    let event = try #require(state.eventCapture.report().events.first)
    #expect(state.eventCapture.report().events.count == 1)
    #expect(event.channel == 26 && event.startInputFrame == 96_070 && event.zeroFrames == 7 && event.windowComplete)
    #expect(event.frames[16].sampleBits[25] == 0 && event.frames[15].sampleBits[25] != 0)
    #expect(state.channels[25].longestZeroRun == 7 && state.channels[3].longestZeroRun == 0)
    // A 16-wide buffer handed to a 32-wide state is refused, not misread.
    let refused = ContinuousState(seconds: 5, amplitude: 0.1, width: 32)
    _ = drive(width: 16, callbacks: 1, input: { _, _ in 0.1 }) { refused.process($0, $2, $1, $2) }
    #expect(refused.invalidBuffers == 1 && refused.outputFrames == 0)
}

@Test func bitExactAt32KeepsChannels1To16AndLocksEachUpperChannelOnItsOwn() {
    let (_, out16) = bitExactRun(width: 16)
    let (_, out32) = bitExactRun(width: 32)
    for c in 0..<16 { #expect(column(out32, width: 32, c) == column(out16, width: 16, c)) }
    #expect(Set((0..<32).map { hash(column(out32, width: 32, $0)) }).count == 32)
    // A loop that returns each output on its own input: all 32 lock on their own sequence.
    let looped = BitExactState(seconds: 5, gain: .unity, width: 32)
    var previous = [Float](repeating: 0, count: 64 * 32)
    for n in 0..<4 {
        let returned = previous
        previous = drive(width: 32, callbacks: 1, input: { f, c in returned[f * 32 + c] }) {
            looped.process($0, Double(n * 64), $1, Double(n * 64) + $2)
        }
    }
    #expect(looped.channels.enumerated().allSatisfy { $0.element.source == $0.offset + 1 && $0.element.lostLocks == 0 })
    #expect(BitExactReport.passes(looped.channels, loopChannels: 32, fullScaleDue: false,
        inputDiscontinuities: 0, outputDiscontinuities: 0, invalidBuffers: 0))
    // Output 20's sequence arriving on input 3 is named as output 20.
    var crossed = BitExactChannel(gain: .unity, width: 32)
    var code = UInt32(19) &* 0x0001_0001
    for frame in 0..<8 {
        code = BitExactSequence.next(code, channel: 19)
        crossed.observe(BitExactSequence.sample(wire: BitExactSequence.wire(code, .unity), .unity), frame: frame)
    }
    #expect(crossed.source == 20)
}

@Test func hostGainAt32KeepsTheOldCodesAndSolves() throws {
    for step in 0..<HostGainCalibration.steps {
        for channel in 16..<32 {
            let code = abs(HostGainCalibration.code(step: step, channel: channel))
            if step < 2 { #expect(code < 5_000) } else { #expect(code > 8_000_000 && code < 8_388_590) }
        }
    }
    let codes = (0..<HostGainCalibration.steps).flatMap { s in (0..<32).map { HostGainCalibration.code(step: s, channel: $0) } }
    #expect(Set(codes).count == codes.count)
    // Unity both ways: every reading is the code sent.
    let readings32 = (0..<HostGainCalibration.steps).map { s in (0..<32).map { HostGainCalibration.sample(step: s, channel: $0) } }
    let gain = try HostGainCalibration.solve(readings32)
    #expect(gain.outputGain == 1 && gain.inputGain == 1)
    #expect(try HostGainCalibration.solve(readings32, loopChannels: 16) == HostGainCalibration.solve(readings32.map { Array($0.prefix(16)) }))
    #expect(throws: HostGainError.self) { try HostGainCalibration.solve(readings32.map { Array($0.prefix(20)) }) }
    #expect(throws: HostGainError.self) { try HostGainCalibration.solve(readings32.map { Array($0.prefix(16)) }, loopChannels: 17) }
    let state = HostGainState(stepFrames: 64, width: 32)
    _ = drive(width: 32, callbacks: 5, input: { _, _ in 0.25 }) { i, o, _ in state.process(i, o) }
    #expect(state.readings.allSatisfy { $0.count == 32 && $0.allSatisfy { $0 == 0.25 } })
}

private func device(input: UInt32, output: UInt32) -> CoreAudioDeviceSnapshot {
    func direction(_ channels: UInt32) -> DirectionSnapshot {
        DirectionSnapshot(channels: channels, deviceLatencyFrames: nil, safetyOffsetFrames: nil, channelNames: [],
            streams: [StreamFormatSnapshot(streamID: 1, sampleRate: 48_000, formatID: "lpcm", formatFlagsHex: "0x9",
                channels: channels, bitsPerChannel: 32, bytesPerFrame: 4 * channels, framesPerPacket: 1,
                interleaved: true, latencyFrames: nil)])
    }
    return CoreAudioDeviceSnapshot(capturedAt: "", deviceID: 1, name: "test", uid: nil, manufacturer: nil,
        transportType: nil, nominalSampleRate: 48_000, actualSampleRate: nil, bufferFrameSize: 32,
        bufferFrameSizeRanges: [], isAlive: nil, input: direction(input), output: direction(output))
}

@Test func widthAndLoopChannelsComeFromTheDevice() throws {
    #expect(try SoakRate.validate(device(input: 16, output: 16), bufferFrames: 32) == (48_000, 16))
    #expect(try SoakRate.validate(device(input: 32, output: 32), bufferFrames: 32) == (48_000, 32))
    for (i, o) in [(16, 32), (32, 16), (24, 24), (8, 8)] as [(UInt32, UInt32)] {
        #expect(throws: CoreAudioInspectionError.self) { try SoakRate.validate(device(input: i, output: o), bufferFrames: 32) }
    }
    #expect(try SoakRate.loopChannels(nil, width: 16) == 16)
    #expect(try SoakRate.loopChannels(nil, width: 32) == 32)
    #expect(try SoakRate.loopChannels(8, width: 16) == 8)
    #expect(try SoakRate.loopChannels(32, width: 32) == 32)
    #expect(throws: CoreAudioInspectionError.self) { try SoakRate.loopChannels(17, width: 16) }
    #expect(throws: CoreAudioInspectionError.self) { try SoakRate.loopChannels(0, width: 32) }
    #expect(throws: CoreAudioInspectionError.self) { try SoakRate.loopChannels(33, width: 32) }
}
