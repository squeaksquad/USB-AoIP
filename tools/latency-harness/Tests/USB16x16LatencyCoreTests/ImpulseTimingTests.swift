import Foundation
import Testing
@testable import USB16x16LatencyCore

@Test func leadInAcceptsOnlyFiniteBoundedValues() {
    #expect(MeasureOptions.parseLeadInMilliseconds("500") == 500)
    #expect(MeasureOptions.parseLeadInMilliseconds("0.5") == 0.5)
    #expect(MeasureOptions.parseLeadInMilliseconds("10000") == 10_000)
    for bad in ["0", "-1", "10000.1", "nan", "inf", "-inf", "", "abc"] {
        #expect(MeasureOptions.parseLeadInMilliseconds(bad) == nil, "\(bad)")
    }
}

@Test func recorderKeepsFirstMarkerFirstDiscontinuitiesAndPeak() {
    var r = ImpulseTimingRecorder()
    // Callback 0: frame 0, 100 ns.
    r.begin(entryNanoseconds: 1_000, entryFrame: 0)
    r.end(exitNanoseconds: 1_100)
    // Callback 1: frame 32, output jumps +3, marker written, 400 ns.
    r.begin(entryNanoseconds: 2_000, entryFrame: 32)
    r.discontinuity(.output, deltaSamples: 3)
    r.markerWritten(appendStartNanoseconds: 2_100, appendEndNanoseconds: 2_130)
    r.end(exitNanoseconds: 2_400)
    // Callback 2: frame 64, input slips -32, a second output jump, another marker, 900 ns.
    r.begin(entryNanoseconds: 3_500, entryFrame: 64)
    r.discontinuity(.input, deltaSamples: -32)
    r.discontinuity(.output, deltaSamples: 7)
    r.markerWritten(appendStartNanoseconds: 3_600, appendEndNanoseconds: 3_610)
    r.end(exitNanoseconds: 4_400)
    // Callback 3: shorter, does not displace the peak.
    r.begin(entryNanoseconds: 5_000, entryFrame: 96)
    r.end(exitNanoseconds: 5_050)

    let t = r.trace
    #expect(t.callbacks == 4)
    #expect(t.firstMarkerCallbackIndex == 1)
    #expect(t.firstMarkerEntryFrame == 32)
    #expect(t.firstMarkerCallbackDurationNanoseconds == 400)
    #expect(t.firstMarkerSinceFirstEntryNanoseconds == 1_000)
    #expect(t.firstOutputDiscontinuity == TimestampDiscontinuity(
        callbackIndex: 1, callbackOutputFrame: 32, deltaSamples: 3,
        previousCallbackDurationNanoseconds: 100, sincePreviousEntryNanoseconds: 1_000))
    #expect(t.firstInputDiscontinuity == TimestampDiscontinuity(
        callbackIndex: 2, callbackOutputFrame: 64, deltaSamples: -32,
        previousCallbackDurationNanoseconds: 400, sincePreviousEntryNanoseconds: 1_500))
    #expect(t.peakCallbackDurationNanoseconds == 900)
    #expect(t.peakCallbackIndex == 2)
    #expect(t.peakCallbackEntryFrame == 64)
    #expect(t.firstMarkerAppendNanoseconds == 30)
    #expect(t.firstMarkerAppendSinceEntryNanoseconds == 100)
    #expect(t.peakAppendNanoseconds == 30)
    #expect(t.peakAppendMarkerIndex == 0)
}

@Test func recorderKeepsFirstAppendSpanAndPeakOverMarkers() {
    var r = ImpulseTimingRecorder()
    // Callback 0: no marker.
    r.begin(entryNanoseconds: 1_000, entryFrame: 0)
    r.end(exitNanoseconds: 1_050)
    // Callback 1: marker 0 (append 2_200..2_250) and marker 1 (2_300..2_310).
    r.begin(entryNanoseconds: 2_000, entryFrame: 32)
    r.markerWritten(appendStartNanoseconds: 2_200, appendEndNanoseconds: 2_250)
    r.markerWritten(appendStartNanoseconds: 2_300, appendEndNanoseconds: 2_310)
    r.end(exitNanoseconds: 2_400)
    // Callback 2: marker 2 is the longest append (800 ns).
    r.begin(entryNanoseconds: 3_000, entryFrame: 64)
    r.markerWritten(appendStartNanoseconds: 3_100, appendEndNanoseconds: 3_900)
    r.end(exitNanoseconds: 4_000)
    // Callback 3: marker 3 ties the peak and does not displace it.
    r.begin(entryNanoseconds: 5_000, entryFrame: 96)
    r.markerWritten(appendStartNanoseconds: 5_010, appendEndNanoseconds: 5_810)
    r.end(exitNanoseconds: 5_900)

    let t = r.trace
    #expect(t.firstMarkerCallbackIndex == 1)
    #expect(t.firstMarkerAppendNanoseconds == 50)
    #expect(t.firstMarkerAppendSinceEntryNanoseconds == 200)
    #expect(t.peakAppendNanoseconds == 800)
    #expect(t.peakAppendMarkerIndex == 2)
}

@Test func appendSpanClampsWhenClockGoesBack() {
    var r = ImpulseTimingRecorder()
    r.begin(entryNanoseconds: 1_000, entryFrame: 0)
    // Append starts before entry and ends before it starts: both clamp to 0.
    r.markerWritten(appendStartNanoseconds: 900, appendEndNanoseconds: 800)
    r.end(exitNanoseconds: 1_100)
    let t = r.trace
    #expect(t.firstMarkerAppendNanoseconds == 0)
    #expect(t.firstMarkerAppendSinceEntryNanoseconds == 0)
    #expect(t.peakAppendNanoseconds == 0)
    #expect(t.peakAppendMarkerIndex == 0)
}

@Test func traceWithoutMarkersEncodesNoAppendKeys() throws {
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.sortedKeys]
    let json = String(decoding: try encoder.encode(ImpulseTimingTrace()), as: UTF8.self)
    #expect(!json.contains("Append"))
}

@Test func discontinuityOnFirstCallbackHasNoPrevious() {
    var r = ImpulseTimingRecorder()
    r.begin(entryNanoseconds: 10, entryFrame: 0)
    r.discontinuity(.input, deltaSamples: 1.5)
    r.end(exitNanoseconds: 5) // clock never goes back; clamp to 0
    let d = r.trace.firstInputDiscontinuity
    #expect(d?.previousCallbackDurationNanoseconds == nil)
    #expect(d?.sincePreviousEntryNanoseconds == nil)
    #expect(r.trace.peakCallbackDurationNanoseconds == 0)
    #expect(r.trace.peakCallbackIndex == 0)
    #expect(r.trace.firstMarkerCallbackIndex == nil)
    #expect(r.trace.firstMarkerAppendNanoseconds == nil)
    #expect(r.trace.peakAppendMarkerIndex == nil)
}

@Test func optionsOffKeepConfigurationJSONKeys() throws {
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.sortedKeys]
    let off = String(decoding: try encoder.encode(LiveMeasurementConfiguration()), as: UTF8.self)
    #expect(!off.contains("reserveImpulseTimes"))
    #expect(!off.contains("traceImpulseTiming"))
    #expect(off.contains("\"leadInMilliseconds\":500"))
    let on = String(decoding: try encoder.encode(LiveMeasurementConfiguration(
        reserveImpulseTimes: true, traceImpulseTiming: true)), as: UTF8.self)
    #expect(on.contains("\"reserveImpulseTimes\":true"))
    #expect(on.contains("\"traceImpulseTiming\":true"))
    // A configuration written before these options decodes.
    let old = try JSONDecoder().decode(LiveMeasurementConfiguration.self, from: Data(off.utf8))
    #expect(old == LiveMeasurementConfiguration())
}

@Test func impulseTimesReservedByDefault() {
    #expect(LiveMeasurementConfiguration().reservesImpulseTimes)
    #expect(LiveMeasurementConfiguration(reserveImpulseTimes: true).reservesImpulseTimes)
    #expect(!LiveMeasurementConfiguration(reserveImpulseTimes: false).reservesImpulseTimes)
}

@Test func reserveImpulseTimesFlags() {
    #expect(MeasureOptions.reserveImpulseTimes(reserveFlag: false, noReserveFlag: false) == true)
    #expect(MeasureOptions.reserveImpulseTimes(reserveFlag: true, noReserveFlag: false) == true)
    #expect(MeasureOptions.reserveImpulseTimes(reserveFlag: false, noReserveFlag: true) == false)
    #expect(MeasureOptions.reserveImpulseTimes(reserveFlag: true, noReserveFlag: true) == nil)
}

@Test func optOutIsRecordedInConfigurationJSON() throws {
    let encoder = JSONEncoder()
    encoder.outputFormatting = [.sortedKeys]
    let off = String(decoding: try encoder.encode(LiveMeasurementConfiguration(
        reserveImpulseTimes: false)), as: UTF8.self)
    #expect(off.contains("\"reserveImpulseTimes\":false"))
    let decoded = try JSONDecoder().decode(LiveMeasurementConfiguration.self, from: Data(off.utf8))
    #expect(!decoded.reservesImpulseTimes)
}
