import CoreAudio
import Foundation

// Bounded statistics: no recording buffer grows with the soak duration.
public struct ChannelActivity: Encodable, Sendable {
    public private(set) var samples = 0
    public private(set) var peak: Float = 0
    public private(set) var sumSquares: Double = 0
    public private(set) var longestZeroRun = 0
    public private(set) var nonFinite = 0
    public private(set) var fullScaleSamples = 0
    private var zeroRun = 0
    public var rms: Double { samples > 0 ? sqrt(sumSquares / Double(samples)) : 0 }

    private enum CodingKeys: String, CodingKey {
        case samples, peak, rms, longestZeroRun, nonFinite, fullScaleSamples
    }
    public func encode(to encoder: any Encoder) throws {
        var values = encoder.container(keyedBy: CodingKeys.self)
        try values.encode(samples, forKey: .samples)
        try values.encode(peak, forKey: .peak)
        try values.encode(rms, forKey: .rms)
        try values.encode(longestZeroRun, forKey: .longestZeroRun)
        try values.encode(nonFinite, forKey: .nonFinite)
        try values.encode(fullScaleSamples, forKey: .fullScaleSamples)
    }

    mutating func observe(_ value: Float) {
        samples += 1
        guard value.isFinite else { nonFinite += 1; zeroRun = 0; return }
        peak = max(peak, abs(value))
        sumSquares += Double(value) * Double(value)
        if abs(value) >= 1 { fullScaleSamples += 1 }
        zeroRun = value == 0 ? zeroRun + 1 : 0
        longestZeroRun = max(longestZeroRun, zeroRun)
    }
}

public struct ContinuousLoadReport: Encodable, Sendable {
    public let kind = "continuous-activity-not-latency"
    public let device: CoreAudioDeviceSnapshot
    public let sampleRate: Int
    public let seconds: Int
    public let amplitude: Float
    public let warmupSeconds = 2
    public let outputFrames: Int
    public let inputFrames: Int
    public let inputDiscontinuities: Int
    public let outputDiscontinuities: Int
    public let invalidBuffers: Int
    public let invalidTimestamps: Int
    public let channels: [ChannelActivity]
    public let eventCapture: ContinuousEventReport
}

final class ContinuousState: @unchecked Sendable {
    let totalFrames: Int
    let warmupFrames: Int
    let amplitude: Float
    let finished = DispatchSemaphore(value: 0)
    var outputFrames = 0
    var inputFrames = 0
    var inputDiscontinuities = 0
    var outputDiscontinuities = 0
    var invalidBuffers = 0
    var invalidTimestamps = 0
    let width: Int
    var channels: [ChannelActivity]
    let eventCapture: ContinuousEventCapture
    // Channels 1-16 draw from the one stream they always have, interleaved 16 to a
    // frame, so they carry the same stimulus at either width; 17-32 draw from a
    // second stream the same way (ContinuousEventCapture.stimulusSeedHigh).
    var load = DeterministicChannelLoad()
    var loadHigh = DeterministicChannelLoad(seed: ContinuousEventCapture.stimulusSeedHigh)
    var expectedInput: Double?
    var expectedOutput: Double?
    var signaled = false

    init(seconds: Int, amplitude: Float, sampleRate: Int = 48_000, width: Int = 16) {
        totalFrames = seconds * sampleRate
        warmupFrames = 2 * sampleRate
        self.amplitude = amplitude
        self.width = width
        channels = [ChannelActivity](repeating: ChannelActivity(), count: width)
        eventCapture = ContinuousEventCapture(width: width)
    }

    func process(_ input: UnsafePointer<AudioBufferList>, _ inputTime: Double,
                 _ output: UnsafeMutablePointer<AudioBufferList>, _ outputTime: Double,
                 inputTimeValid: Bool = true, outputTimeValid: Bool = true) {
        let outputs = UnsafeMutableAudioBufferListPointer(output)
        for buffer in outputs {
            if let data = buffer.mData { memset(data, 0, Int(buffer.mDataByteSize)) }
        }
        guard !signaled else { return }
        let bytesPerFrame = 4 * width
        guard outputs.count == 1, let out = outputs.first, out.mNumberChannels == width,
              out.mDataByteSize > 0, Int(out.mDataByteSize) % bytesPerFrame == 0, let outData = out.mData else {
            invalidBuffers += 1
            eventCapture.breakContinuity()
            expectedInput = nil; expectedOutput = nil
            return
        }
        let count = Int(out.mDataByteSize) / bytesPerFrame
        let validOutputTime = outputTimeValid && outputTime.isFinite
        let validInputTime = inputTimeValid && inputTime.isFinite
        var continuityBroken = false
        if !validOutputTime { invalidTimestamps += 1; continuityBroken = true }
        if validOutputTime, let expectedOutput, abs(outputTime - expectedOutput) > 0.5 {
            outputDiscontinuities += 1; continuityBroken = true
        }
        expectedOutput = validOutputTime ? outputTime + Double(count) : nil
        let outputFirstFrame = outputFrames
        let samples = outData.assumingMemoryBound(to: Float.self)
        if !signaled {
            for frame in 0..<count {
                let row = samples.advanced(by: frame * width)
                for channel in 0..<16 { row[channel] = load.next(amplitude: amplitude) }
                for channel in 16..<width { row[channel] = loadHigh.next(amplitude: amplitude) }
            }
            outputFrames += count
        }
        let inputs = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: input))
        if inputs.count == 1, let buffer = inputs.first, buffer.mNumberChannels == width,
           buffer.mDataByteSize > 0, Int(buffer.mDataByteSize) % bytesPerFrame == 0, let data = buffer.mData {
            let frames = Int(buffer.mDataByteSize) / bytesPerFrame
            if !validInputTime { invalidTimestamps += 1; continuityBroken = true }
            if validInputTime, let expectedInput, abs(inputTime - expectedInput) > 0.5 {
                inputDiscontinuities += 1; continuityBroken = true
            }
            expectedInput = validInputTime ? inputTime + Double(frames) : nil
            if !signaled {
                if continuityBroken { eventCapture.breakContinuity() }
                let values = data.assumingMemoryBound(to: Float.self)
                for frame in 0..<frames {
                    let armed = inputFrames + frame >= warmupFrames
                    eventCapture.observe(values.advanced(by: frame * width),
                        inputFrame: inputFrames + frame,
                        inputTime: validInputTime ? inputTime + Double(frame) : nil,
                        outputFrame: outputFirstFrame, outputTime: validOutputTime ? outputTime : nil,
                        outputFrames: count, armed: armed)
                    if armed {
                        for channel in 0..<width { channels[channel].observe(values[frame * width + channel]) }
                    }
                }
                inputFrames += frames
            }
        } else {
            invalidBuffers += 1
            eventCapture.breakContinuity()
            expectedInput = nil
        }
        if !signaled, outputFrames >= totalFrames {
            signaled = true
            finished.signal()
        }
    }
}

// The rate `continuous`, `bitexact` and `hostgain` run at is the device's: its nominal
// rate, which every stream format must match. Only the four rates the multi-rate gadget
// can offer are accepted; at 48 kHz the checks and the refusal are the old ones.
// The width is the device's too: 16 in and 16 out (`USB-AoIP`) or 32 and 32
// (`USB-AoIP 32`, 2026-12-11); anything else is refused.
enum SoakRate {
    static let accepted = [44_100, 48_000, 88_200, 96_000]
    static let widths = [16, 32]

    static func validate(_ device: CoreAudioDeviceSnapshot, bufferFrames: UInt32) throws -> (rate: Int, width: Int) {
        let nominal = device.nominalSampleRate
        let rate = accepted.first { Double($0) == nominal }
        let width = Int(device.input.channels)
        guard let rate, widths.contains(width), Int(device.output.channels) == width,
              device.bufferFrameSize == bufferFrames,
              (device.input.streams + device.output.streams).allSatisfy({
                  $0.formatID == "lpcm" && $0.bitsPerChannel == 32 && $0.interleaved &&
                  $0.bytesPerFrame == 4 * width && $0.sampleRate == nominal &&
                  (UInt32($0.formatFlagsHex.replacingOccurrences(of: "0x", with: ""), radix: 16) ?? 0) & 1 == 1
              }) else {
            let label = rate.map { kHz($0) } ?? accepted.map { kHz($0) }.joined(separator: "/")
            throw CoreAudioInspectionError.invalidProperty(
                "\(label) kHz interleaved Float32 16x16 or 32x32 (device is \(device.input.channels) in, \(device.output.channels) out)")
        }
        return (rate, width)
    }

    /// `--loop-channels`: 1...width, default the device's width.
    static func loopChannels(_ requested: Int?, width: Int) throws -> Int {
        let loop = requested ?? width
        guard (1...width).contains(loop) else {
            throw CoreAudioInspectionError.invalidProperty("loop channels \(loop): the device has \(width)")
        }
        return loop
    }

    static func kHz(_ rate: Int) -> String {
        rate % 1000 == 0 ? "\(rate / 1000)" : "\(rate / 1000).\(rate % 1000 / 100)"
    }
}

public enum ContinuousLoad {
    public static func run(deviceName: String, bufferFrames: UInt32,
                           seconds: Int, amplitude: Float) throws -> ContinuousLoadReport {
        guard (5...3600).contains(seconds), amplitude.isFinite, amplitude > 0, amplitude <= 0.1,
              bufferFrames == 32 || bufferFrames == 64 else {
            throw CoreAudioInspectionError.invalidProperty("continuous load settings")
        }
        let before = try CoreAudioInspector.snapshot(named: deviceName)
        let id = AudioDeviceID(before.deviceID)
        try CoreAudioInspector.setBufferFrameSize(bufferFrames, on: id)
        defer { try? CoreAudioInspector.setBufferFrameSize(before.bufferFrameSize, on: id) }
        let device = try CoreAudioInspector.snapshot(named: deviceName)
        let (rate, width) = try SoakRate.validate(device, bufferFrames: bufferFrames)
        let state = ContinuousState(seconds: seconds, amplitude: amplitude, sampleRate: rate, width: width)
        var proc: AudioDeviceIOProcID?
        func check(_ status: OSStatus) throws {
            if status != noErr { throw LiveMeasurementError.io(status, operation: "continuous load") }
        }
        try check(AudioDeviceCreateIOProcIDWithBlock(&proc, id, nil) { _, input, inputTime, output, outputTime in
            state.process(input, inputTime.pointee.mSampleTime, output, outputTime.pointee.mSampleTime,
                inputTimeValid: inputTime.pointee.mFlags.contains(.sampleTimeValid),
                outputTimeValid: outputTime.pointee.mFlags.contains(.sampleTimeValid))
        })
        guard let proc else { throw LiveMeasurementError.noUsableInput }
        defer { AudioDeviceDestroyIOProcID(id, proc) }
        try check(AudioDeviceStart(id, proc))
        let completed = state.finished.wait(timeout: .now() + Double(seconds) + 5) == .success
        try check(AudioDeviceStop(id, proc))
        guard completed else {
            throw LiveMeasurementError.timedOut(callbacks: 0, outputFrames: state.outputFrames,
                                               inputStarted: state.inputFrames > 0, impulses: 0)
        }
        return ContinuousLoadReport(device: device, sampleRate: rate, seconds: seconds, amplitude: amplitude,
            outputFrames: state.outputFrames, inputFrames: state.inputFrames,
            inputDiscontinuities: state.inputDiscontinuities, outputDiscontinuities: state.outputDiscontinuities,
            invalidBuffers: state.invalidBuffers, invalidTimestamps: state.invalidTimestamps,
            channels: state.channels, eventCapture: state.eventCapture.report())
    }
}
