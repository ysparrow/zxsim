import Foundation
import XCTest
import ZXMachine

/// Repository root (two levels above this file's directory).
let repoRoot: URL = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
func repoFile(_ p: String) -> URL { repoRoot.appendingPathComponent(p) }
func readRepo(_ p: String) throws -> [UInt8] { [UInt8](try Data(contentsOf: repoFile(p))) }
let slowTests = ProcessInfo.processInfo.environment["ZXSLOW"] == "1"

/// Wrapper around a ZXMachine with typing / screen-text helpers.
final class Spec {
    let m: OpaquePointer
    var rom: [UInt8]
    var frame = 0
    private var scheduled: [Int: [((Int, Int), Bool)]] = [:]
    var audio: [Float] = []
    var recordAudio = false

    init(trdos: Bool = false, kempston: Bool = false) throws {
        rom = try readRepo("roms/48.rom")
        m = rom.withUnsafeBufferPointer { zx_machine_create($0.baseAddress)! }
        zx_machine_set_kempston_enabled(m, kempston ? 1 : 0)
        if trdos {
            let t = try readRepo("roms/trdos.rom")
            XCTAssertEqual(t.withUnsafeBufferPointer { zx_machine_load_trdos_rom(m, $0.baseAddress, t.count) }, 1)
        }
    }
    deinit { zx_machine_free(m) }

    // MARK: running
    func run(_ n: Int) {
        var scratch = [Float](repeating: 0, count: 4096)
        for _ in 0..<n {
            frame += 1
            if let evs = scheduled[frame] { for (k, p) in evs { zx_machine_key(m, Int32(k.0), Int32(k.1), p ? 1 : 0) } }
            zx_machine_run_frame(m)
            let c = zx_machine_audio_read(m, &scratch, scratch.count)
            if recordAudio { audio.append(contentsOf: scratch[0..<c]) }
        }
    }
    var fb: UnsafePointer<UInt8> { zx_machine_framebuffer(m)! }
    func px(_ x: Int, _ y: Int) -> UInt8 { fb[y * Int(ZX_SCREEN_W) + x] }

    @discardableResult
    func load(_ data: [UInt8], _ name: String) -> (Bool, String) {
        var err = [CChar](repeating: 0, count: 256)
        let ok = data.withUnsafeBufferPointer { zx_machine_load_file(m, $0.baseAddress, data.count, name, &err, 256) }
        return (ok != 0, String(decoding: err.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self))
    }
    func loadFile(_ path: String) throws -> (Bool, String) { load(try readRepo(path), (path as NSString).lastPathComponent) }

    // MARK: keys
    static let keyTable: [Character: (Int, Int)] = {
        var t: [Character: (Int, Int)] = [:]
        let rows: [[Character]] = [
            ["\u{1}", "Z", "X", "C", "V"], ["A", "S", "D", "F", "G"], ["Q", "W", "E", "R", "T"],
            ["1", "2", "3", "4", "5"], ["0", "9", "8", "7", "6"], ["P", "O", "I", "U", "Y"],
            ["\u{2}", "L", "K", "J", "H"], ["\u{3}", "\u{4}", "M", "N", "B"],
        ]
        for (r, row) in rows.enumerated() { for (b, c) in row.enumerated() { t[c] = (r, b) } }
        return t
    }()
    static let symChars: [Character: Character] = ["\"": "P", ",": "N", ".": "M", ";": "O", ":": "Z", "_": "0", "-": "J", "+": "K", "*": "B", "=": "L"]
    static func named(_ n: String) -> (Int, Int)? {
        switch n.uppercased() {
        case "ENTER": return keyTable["\u{2}"]
        case "SPACE": return keyTable["\u{3}"]
        case "CAPS": return keyTable["\u{1}"]
        case "SYMBOL": return keyTable["\u{4}"]
        default: return n.count == 1 ? keyTable[Character(n.uppercased())] : nil
        }
    }
    /// Schedules typing starting `after` frames from now (tokens separated by spaces, chords with +).
    /// Returns the frame at which the typing is finished.
    @discardableResult
    func type(_ text: String, after: Int = 0, hold: Int = 4, gap: Int = 6) -> Int {
        var t = frame + 1 + after
        for tok in text.split(separator: " ").map(String.init) {
            var combos: [[(Int, Int)]] = []
            let parts = tok.split(separator: "+", omittingEmptySubsequences: false).map(String.init)
            if tok.count > 1, let k = Self.named(tok) { combos = [[k]] }
            else if parts.count >= 2, parts.allSatisfy({ Self.named($0) != nil }) { combos = [parts.map { Self.named($0)! }] }
            else {
                for ch in tok {
                    if let s = Self.symChars[ch] { combos.append([Self.named("SYMBOL")!, Self.keyTable[s]!]) }
                    else if let k = Self.keyTable[Character(ch.uppercased())] { combos.append([k]) }
                }
            }
            for c in combos {
                for k in c { scheduled[t, default: []].append((k, true)); scheduled[t + hold, default: []].append((k, false)) }
                t += hold + gap
            }
        }
        return t
    }

    // MARK: memory / screen
    func peek(_ a: Int) -> UInt8 { zx_machine_peek(m, UInt16(a & 0xFFFF)) }
    func poke(_ a: Int, _ v: UInt8) { zx_machine_poke(m, UInt16(a & 0xFFFF), v) }
    func bytes(_ a: Int, _ n: Int) -> [UInt8] { (0..<n).map { peek(a + $0) } }

    func screenText() -> [String] {
        var font: [[UInt8]] = []
        for c in 0..<96 { font.append(Array(rom[(0x3D00 + c * 8)..<(0x3D00 + c * 8 + 8)])) }
        var lines: [String] = []
        for row in 0..<24 {
            var s = ""
            for col in 0..<32 {
                var cell = [UInt8](repeating: 0, count: 8)
                for l in 0..<8 {
                    let y = row * 8 + l
                    cell[l] = peek(0x4000 | ((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2) | col)
                }
                if cell.allSatisfy({ $0 == 0 }) { s.append(" ") }
                else if let i = font.firstIndex(of: cell) { s.append(i == 95 ? "©" : Character(UnicodeScalar(UInt8(32 + i)))) }
                else { s.append("?") }
            }
            lines.append(s)
        }
        return lines
    }
    func screenContains(_ t: String) -> Bool { screenText().joined(separator: "\n").contains(t) }
    /// Runs until the text is on the screen (checking every 5 frames) or maxFrames pass.
    func run(until text: String, maxFrames: Int) -> Bool {
        var n = 0
        while n < maxFrames { run(5); n += 5; if screenContains(text) { return true } }
        return false
    }
}

// MARK: builders

func makeTapBlock(flag: UInt8, _ payload: [UInt8]) -> [UInt8] {
    var b: [UInt8] = [flag] + payload
    b.append(b.reduce(0, ^))
    return [UInt8(b.count & 255), UInt8(b.count >> 8)] + b
}
func makeCodeTap(name: String, start: UInt16, _ data: [UInt8]) -> [UInt8] {
    var n = Array(name.utf8.prefix(10)); while n.count < 10 { n.append(32) }
    let hdr: [UInt8] = [3] + n + [UInt8(data.count & 255), UInt8(data.count >> 8), UInt8(start & 255), UInt8(start >> 8), 0, 0x80]
    return makeTapBlock(flag: 0, hdr) + makeTapBlock(flag: 0xFF, data)
}
/// .sna (48K) with the given code at 0x8000, PC = 0x8000, interrupts disabled.
func makeSna(code: [UInt8], border: UInt8 = 0) -> [UInt8] {
    var d = [UInt8](repeating: 0, count: 27 + 49152)
    d[23] = 0x00; d[24] = 0x70            // SP = 0x7000
    d[25] = 1                              // IM 1
    d[26] = border
    for (i, b) in code.enumerated() { d[27 + 0x4000 + i] = b }
    d[27 + (0x7000 - 0x4000)] = 0x00; d[27 + (0x7000 - 0x4000) + 1] = 0x80   // return address 0x8000
    return d
}
