import XCTest
import ZXTape

typealias Tape = OpaquePointer

// MARK: - Byte builders

func le16(_ v: Int) -> [UInt8] { [UInt8(v & 255), UInt8((v >> 8) & 255)] }
func le24(_ v: Int) -> [UInt8] { le16(v) + [UInt8((v >> 16) & 255)] }
func le32(_ v: Int) -> [UInt8] { le16(v) + le16(v >> 16) }

func xorSum(_ b: [UInt8]) -> UInt8 { b.reduce(0, ^) }

/// flag + payload + xor checksum (the bytes the ROM loader sees).
func stdBlock(flag: UInt8, payload: [UInt8]) -> [UInt8] {
    let body = [flag] + payload
    return body + [xorSum(body)]
}

/// 19-byte ROM header block (flag 0).
func headerBlock(type: UInt8, name: String, length: Int, p1: Int = 0, p2: Int = 0) -> [UInt8] {
    var n = Array(name.utf8.prefix(10))
    while n.count < 10 { n.append(0x20) }
    return stdBlock(flag: 0, payload: [type] + n + le16(length) + le16(p1) + le16(p2))
}

func tapFile(_ blocks: [[UInt8]]) -> [UInt8] {
    blocks.flatMap { le16($0.count) + $0 }
}

func testPayload(_ n: Int, seed: UInt32 = 1) -> [UInt8] {
    var s = seed &* 2654435761 &+ 12345
    return (0..<n).map { _ in
        s = s &* 1664525 &+ 1013904223
        return UInt8(truncatingIfNeeded: s >> 24)
    }
}

struct TZXBuilder {
    var bytes: [UInt8] = Array("ZXTape!".utf8) + [0x1A, 1, 20]
    mutating func add(_ id: UInt8, _ body: [UInt8] = []) { bytes.append(id); bytes += body }
    mutating func std(_ data: [UInt8], pause: Int = 1000) { add(0x10, le16(pause) + le16(data.count) + data) }
    mutating func turbo(pilot: Int, s1: Int, s2: Int, b0: Int, b1: Int, pilotN: Int,
                        used: Int = 8, pause: Int = 1000, _ data: [UInt8]) {
        add(0x11, le16(pilot) + le16(s1) + le16(s2) + le16(b0) + le16(b1) + le16(pilotN)
            + [UInt8(used)] + le16(pause) + le24(data.count) + data)
    }
    mutating func tone(len: Int, count: Int) { add(0x12, le16(len) + le16(count)) }
    mutating func pulses(_ p: [Int]) { add(0x13, [UInt8(p.count)] + p.flatMap { le16($0) }) }
    mutating func pure(b0: Int, b1: Int, used: Int = 8, pause: Int = 1000, _ data: [UInt8]) {
        add(0x14, le16(b0) + le16(b1) + [UInt8(used)] + le16(pause) + le24(data.count) + data)
    }
    mutating func direct(ts: Int, used: Int = 8, pause: Int = 1000, _ data: [UInt8]) {
        add(0x15, le16(ts) + le16(pause) + [UInt8(used)] + le24(data.count) + data)
    }
    mutating func pause(_ ms: Int) { add(0x20, le16(ms)) }
    mutating func dword(_ id: UInt8, _ body: [UInt8]) { add(id, le32(body.count) + body) }
}

// MARK: - Tape wrappers

func openTape(_ bytes: [UInt8], _ fmt: ZXTapeFormat = ZX_TAPE_AUTO,
              file: StaticString = #filePath, line: UInt = #line) -> Tape? {
    var err = [CChar](repeating: 0, count: 256)
    let t = bytes.withUnsafeBufferPointer { zx_tape_open($0.baseAddress, $0.count, fmt, &err, 256) }
    if t == nil { XCTFail("open failed: \(String(cString: err))", file: file, line: line) }
    return t
}

/// Runs the tape (already playing) edge by edge. Returns the elapsed time of each
/// level change. The first element is always 1 (the initial low level before the
/// first pulse); the rest are the pulse widths.
func runEdges(_ t: Tape, limit: Int = 5_000_000) -> [UInt32] {
    var out = [UInt32]()
    var el: UInt32 = 0
    while out.count < limit, zx_tape_next_edge(t, 0x7fff_ffff, &el) != 0 {
        out.append(el)
    }
    return out
}

/// Pulse widths of the whole tape (starts playback).
func pulseWidths(_ t: Tape) -> [UInt32] {
    zx_tape_play(t)
    return Array(runEdges(t).dropFirst())
}

/// Emulates the ROM loader polling the EAR bit every `step` T-states.
func pollIntervals(_ t: Tape, step: UInt32 = 59) -> [UInt32] {
    zx_tape_play(t)
    var out = [UInt32]()
    var level = zx_tape_advance(t, 0)
    var count: UInt32 = 0
    while zx_tape_is_playing(t) != 0 {
        let l = zx_tape_advance(t, step)
        count += 1
        if l != level {
            out.append(count * step)
            count = 0
            level = l
        }
    }
    return Array(out.dropFirst())
}

// MARK: - ROM-like pulse decoder

struct DecodeParams {
    var pilot: ClosedRange<UInt32> = 1800...2700
    var syncMax: UInt32 = 1200
    var bitThreshold: UInt32 = 2565     // sum of both pulses of a bit
    var pulseMax: UInt32 = 3000
    var minPilot = 256
}

/// Decodes blocks from pulse widths the way the ROM loader does: a run of
/// pilot-length pulses, two short sync pulses, then pulse pairs (bit = pair sum
/// above threshold). Returns the decoded bits per block.
func decodeBits(_ iv: [UInt32], _ p: DecodeParams = DecodeParams()) -> [[UInt8]] {
    var blocks = [[UInt8]]()
    var i = 0
    let n = iv.count
    while i < n {
        var run = 0
        while i < n && p.pilot.contains(iv[i]) { run += 1; i += 1 }
        if run < p.minPilot { if run == 0 { i += 1 }; continue }
        guard i + 1 < n, iv[i] < p.syncMax, iv[i + 1] < p.syncMax else { continue }
        i += 2
        var bits = [UInt8]()
        while i + 1 < n && iv[i] < p.pulseMax && iv[i + 1] < p.pulseMax {
            bits.append(iv[i] + iv[i + 1] > p.bitThreshold ? 1 : 0)
            i += 2
        }
        blocks.append(bits)
    }
    return blocks
}

func decodeBlocks(_ iv: [UInt32], _ p: DecodeParams = DecodeParams()) -> [[UInt8]] {
    decodeBits(iv, p).map { bits in
        stride(from: 0, to: bits.count - bits.count % 8, by: 8).map { k in
            bits[k..<k + 8].reduce(0) { ($0 << 1) | $1 }
        }
    }
}

// MARK: - WAV rendering

struct WavOptions {
    var rate = 44100
    var bits = 16
    var float = false
    var channels = 1
    var amp: Float = 0.5
    var dc: Float = 0
    var noise: Float = 0
    var lowpassHz: Float = 0
    var invert = false
    var tail = 0.2        // seconds of silence appended
}

/// Samples the tape's EAR line at `rate` and writes a WAV file.
func renderWav(_ t: Tape, _ o: WavOptions = WavOptions()) -> [UInt8] {
    zx_tape_play(t)
    var samples = [Float]()
    var prevT: Int64 = 0
    var i: Int64 = 0
    var lp: Float = -o.amp
    let a: Float = o.lowpassHz > 0 ? 1 - exp(-2 * Float.pi * o.lowpassHz / Float(o.rate)) : 1
    var rng: UInt32 = 987654321
    func rnd() -> Float {
        rng = rng &* 1664525 &+ 1013904223
        return Float(rng >> 8) / Float(1 << 24) * 2 - 1
    }
    var tailLeft = Int(o.tail * Double(o.rate))
    while true {
        let target = Int64((Double(i) * 3_500_000.0 / Double(o.rate)).rounded())
        let level = zx_tape_advance(t, UInt32(target - prevT))
        prevT = target
        var v: Float = (level != 0) == !o.invert ? o.amp : -o.amp
        lp += (v - lp) * a
        v = lp + o.dc + rnd() * o.noise
        samples.append(v)
        i += 1
        if zx_tape_is_playing(t) == 0 {
            tailLeft -= 1
            if tailLeft <= 0 { break }
        }
    }
    return encodeWav(samples, o)
}

func encodeWav(_ s: [Float], _ o: WavOptions) -> [UInt8] {
    var pcm = [UInt8]()
    let bytesPer = o.bits / 8
    pcm.reserveCapacity(s.count * o.channels * bytesPer)
    func put(_ v: Float) {
        let c = max(-1, min(1, v))
        if o.float {
            pcm += le32(Int(c.bitPattern))
            return
        }
        switch o.bits {
        case 8: pcm.append(UInt8(max(0, min(255, (c * 127).rounded() + 128))))
        case 16: pcm += le16(Int(Int16((c * 32767).rounded())) & 0xFFFF)
        case 24: pcm += le24(Int(Int32((c * 8388607).rounded())) & 0xFFFFFF)
        default: pcm += le32(Int(Int32((Double(c) * 2147483647).rounded())) & 0xFFFF_FFFF)
        }
    }
    for v in s {
        put(v)
        if o.channels >= 2 { put(v * 0.8) }
        if o.channels >= 3 { put(v * 0.6) }
    }
    var out = Array("RIFF".utf8) + le32(36 + pcm.count) + Array("WAVE".utf8)
    out += Array("fmt ".utf8) + le32(16) + le16(o.float ? 3 : 1) + le16(o.channels) + le32(o.rate)
        + le32(o.rate * o.channels * bytesPer) + le16(o.channels * bytesPer) + le16(o.bits)
    out += Array("data".utf8) + le32(pcm.count) + pcm
    return out
}
