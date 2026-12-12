import Foundation

/// Options of `measure`. Parsing lives here so it can be tested without the
/// executable or a device.
public enum MeasureOptions {
    /// Longest lead-in `--lead-in-ms` accepts. The capture is sized from it.
    public static let maximumLeadInMilliseconds: Double = 10_000

    /// `--lead-in-ms N`: a finite number of milliseconds, 0 < N <= 10 000.
    public static func parseLeadInMilliseconds(_ text: String) -> Double? {
        guard let value = Double(text), value.isFinite,
              value > 0, value <= maximumLeadInMilliseconds else { return nil }
        return value
    }

    /// The impulse timestamp reservation from `measure`'s two flags. On by
    /// default since 2026-12-12; `--no-reserve-impulse-times` turns it off (for
    /// A/B comparison only) and `--reserve-impulse-times` only states the
    /// default. Nil when both are given.
    public static func reserveImpulseTimes(reserveFlag: Bool, noReserveFlag: Bool) -> Bool? {
        if reserveFlag && noReserveFlag { return nil }
        return !noReserveFlag
    }
}

/// The first timestamp discontinuity seen in one direction.
public struct TimestampDiscontinuity: Codable, Equatable, Sendable {
    /// Zero-based IOProc callback index.
    public let callbackIndex: Int
    /// Output frames rendered before this callback (the harness's frame count).
    public let callbackOutputFrame: Int
    /// Sample time handed in less the sample time expected; signed.
    public let deltaSamples: Double
    /// Duration of the callback before this one; nil on the first callback.
    public let previousCallbackDurationNanoseconds: UInt64?
    /// Entry of this callback less entry of the previous one; nil on the first.
    public let sincePreviousEntryNanoseconds: UInt64?
}

/// Scalar timing of a `measure` run, filled only with `--trace-impulse-timing`.
/// Times are CLOCK_UPTIME_RAW (monotonic) nanoseconds.
public struct ImpulseTimingTrace: Codable, Equatable, Sendable {
    public var callbacks = 0
    /// The callback that wrote the first impulse.
    public var firstMarkerCallbackIndex: Int?
    public var firstMarkerEntryFrame: Int?
    public var firstMarkerCallbackDurationNanoseconds: UInt64?
    /// Entry of that callback less entry of the first callback.
    public var firstMarkerSinceFirstEntryNanoseconds: UInt64?
    public var firstInputDiscontinuity: TimestampDiscontinuity?
    public var firstOutputDiscontinuity: TimestampDiscontinuity?
    public var peakCallbackDurationNanoseconds: UInt64 = 0
    public var peakCallbackIndex: Int?
    public var peakCallbackEntryFrame: Int?
    /// Duration of the first impulse's `append` to the impulse-time array.
    public var firstMarkerAppendNanoseconds: UInt64?
    /// Start of that append less entry of the callback it ran in.
    public var firstMarkerAppendSinceEntryNanoseconds: UInt64?
    /// Longest append over all impulses, and which impulse (0-based).
    public var peakAppendNanoseconds: UInt64?
    public var peakAppendMarkerIndex: Int?

    public init() {}
}

/// Fixed-size recorder driven from the IOProc: value type, scalars only, so
/// nothing allocates or logs on the audio thread. Read only after IO stopped.
public struct ImpulseTimingRecorder: Sendable {
    public enum Direction: Sendable { case input, output }

    public private(set) var trace = ImpulseTimingTrace()
    private var firstEntryNanoseconds: UInt64?
    private var previousEntryNanoseconds: UInt64?
    private var previousDurationNanoseconds: UInt64?
    private var currentIndex = 0
    private var currentEntryNanoseconds: UInt64 = 0
    private var currentEntryFrame = 0
    private var currentWroteMarker = false
    private var markersWritten = 0

    public init() {}

    public mutating func begin(entryNanoseconds: UInt64, entryFrame: Int) {
        currentIndex = trace.callbacks
        trace.callbacks += 1
        currentEntryNanoseconds = entryNanoseconds
        currentEntryFrame = entryFrame
        currentWroteMarker = false
        if firstEntryNanoseconds == nil { firstEntryNanoseconds = entryNanoseconds }
    }

    public mutating func discontinuity(_ direction: Direction, deltaSamples: Double) {
        switch direction {
        case .input where trace.firstInputDiscontinuity == nil:
            trace.firstInputDiscontinuity = makeDiscontinuity(deltaSamples)
        case .output where trace.firstOutputDiscontinuity == nil:
            trace.firstOutputDiscontinuity = makeDiscontinuity(deltaSamples)
        default:
            break
        }
    }

    /// An impulse was written; the two times bracket its `append`.
    public mutating func markerWritten(appendStartNanoseconds: UInt64, appendEndNanoseconds: UInt64) {
        if trace.firstMarkerCallbackIndex == nil { currentWroteMarker = true }
        let span = elapsed(from: appendStartNanoseconds, to: appendEndNanoseconds) ?? 0
        if trace.firstMarkerAppendNanoseconds == nil {
            trace.firstMarkerAppendNanoseconds = span
            trace.firstMarkerAppendSinceEntryNanoseconds =
                elapsed(from: currentEntryNanoseconds, to: appendStartNanoseconds)
        }
        if trace.peakAppendMarkerIndex == nil || span > (trace.peakAppendNanoseconds ?? 0) {
            trace.peakAppendNanoseconds = span
            trace.peakAppendMarkerIndex = markersWritten
        }
        markersWritten += 1
    }

    public mutating func end(exitNanoseconds: UInt64) {
        let duration = exitNanoseconds >= currentEntryNanoseconds
            ? exitNanoseconds - currentEntryNanoseconds : 0
        if trace.peakCallbackIndex == nil || duration > trace.peakCallbackDurationNanoseconds {
            trace.peakCallbackDurationNanoseconds = duration
            trace.peakCallbackIndex = currentIndex
            trace.peakCallbackEntryFrame = currentEntryFrame
        }
        if currentWroteMarker, trace.firstMarkerCallbackIndex == nil {
            trace.firstMarkerCallbackIndex = currentIndex
            trace.firstMarkerEntryFrame = currentEntryFrame
            trace.firstMarkerCallbackDurationNanoseconds = duration
            trace.firstMarkerSinceFirstEntryNanoseconds =
                elapsed(from: firstEntryNanoseconds, to: currentEntryNanoseconds)
        }
        currentWroteMarker = false
        previousEntryNanoseconds = currentEntryNanoseconds
        previousDurationNanoseconds = duration
    }

    private func makeDiscontinuity(_ deltaSamples: Double) -> TimestampDiscontinuity {
        TimestampDiscontinuity(
            callbackIndex: currentIndex,
            callbackOutputFrame: currentEntryFrame,
            deltaSamples: deltaSamples,
            previousCallbackDurationNanoseconds: previousDurationNanoseconds,
            sincePreviousEntryNanoseconds: elapsed(
                from: previousEntryNanoseconds, to: currentEntryNanoseconds
            )
        )
    }

    private func elapsed(from start: UInt64?, to end: UInt64) -> UInt64? {
        guard let start else { return nil }
        return end >= start ? end - start : 0
    }
}
