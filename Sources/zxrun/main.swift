// zxrun - headless runner for the ZX Spectrum 48K machine core.
// Loads the ROMs, optionally media, runs N frames as fast as possible, types
// keys at given frames, writes PNG screenshots (raw palette, no CRT effects),
// prints the 32x24 text of the screen and can record the audio as WAV.
import Foundation
import ImageIO
import UniformTypeIdentifiers
import ZXMachine

let usage = """
usage: zxrun [options]
  --rom FILE            48K ROM (default roms/48.rom)
  --trdos FILE          TR-DOS ROM (default roms/trdos.rom if present)
  --frames N            number of frames to run (default 100)
  --load FILE           load a tap/tzx/wav/trd/scl/sna/z80/zxstate/zip before frame 0
  --load-at F:FILE      load a file at frame F
                        (a .zxstate restores the saved settings too: fast load, issue 2, ...;
                         options you give explicitly, such as --no-fast-load, still win)
  --trdos-boot          reset into TR-DOS at frame 0 (after loading)
  --no-auto-trdos       do not reset into TR-DOS when a disk is loaded
  --auto-load           when a tape is loaded: reset and type LOAD "" automatically
  --no-fast-load        disable the ROM tape trap (real-time loading)
  --no-kempston         disable the Kempston interface on port 0x1F
  --issue2              ULA issue 2 EAR behaviour
  --no-auto-tape        do not start the tape automatically
  --no-fast-save        disable the SA-BYTES trap: SAVE runs in real time and is recorded from the MIC edges
  --record              arm edge recording from the start (for custom savers; ROM SAVE is recorded anyway)
  --save-tape FILE      write everything that was SAVEd to FILE at the end (.tap or .tzx)
  --play-at F           press PLAY on the tape at frame F
  --tape-sound          mix the tape EAR signal into the audio
  --type F:TEXT         type keys starting at frame F (see below)
  --hold N              frames a key is held (default 4), --gap N between keys (default 6; the ROM needs >=5 to see a repeated key)
  --shot F:FILE.png     write a screenshot after frame F (F counted from 1)
  --shot-every N:PREFIX write PREFIX-<frame>.png every N frames
  --text F              print the screen text after frame F ('end' for the last frame)
  --text-every N        print the screen text every N frames when it changed
  --auto-scroll         answer the ROM "scroll?" prompt with a key press
  --stop-on TEXT        stop as soon as TEXT appears on the screen
  --wav FILE            write the audio (48 kHz mono 16-bit)
  --save-z80 F:FILE     save a .z80 v3 snapshot after frame F
  --save-state F:FILE   save a complete .zxstate (exact state, replayable) after frame F
  --save-disk FILE      export drive A as .trd at the end
  --poke-at F:ADDR=VAL  poke memory right before frame F
  --peek ADDR[:N]       print N bytes (default 1) of memory at the end
  --poke ADDR=VAL       poke memory before frame 0 (decimal or 0x..)
  --border-trace F      print the border colour per frame between frame F and the end
  --tape-info           print the tape block list and the tape state at the end
  --quiet               less output
Typing: whitespace-separated tokens. A token is ENTER, SPACE, CAPS, SYMBOL, a chord like
  SYMBOL+P or CAPS+1, or a string of single characters typed one after another
  (letters/digits are plain keys, punctuation uses SYMBOL SHIFT: " is SYMBOL+P).
  Example: --type '150:J"" ENTER'   (LOAD "" in K mode)
"""

struct Opt {
    var rom = "roms/48.rom"
    var trdos = "roms/trdos.rom"
    var frames = 100
    var loads: [String] = []
    var loadAt: [(Int, String)] = []
    var trdosBoot = false
    var autoTrdos = true
    var autoLoad = false
    var fastLoad = true
    var autoTape = true
    var fastSave = true
    var record = false
    var saveTape: String? = nil
    var kempston = true
    var issue3 = true
    var playAt: [Int] = []
    var tapeSound = false
    var types: [(Int, String)] = []
    var hold = 4, gap = 6
    var shots: [(Int, String)] = []
    var shotEvery: (Int, String)? = nil
    var texts: [Int] = []
    var textEvery = 0
    var stopOn: String? = nil
    var wav: String? = nil
    var saveZ80: [(Int, String)] = []
    var saveState: [(Int, String)] = []
    /// settings given on the command line (they override the ones stored in a loaded .zxstate)
    var explicit: Set<String> = []
    var pokes: [(Int, Int)] = []
    var borderTrace: Int? = nil
    var quiet = false
    var tapeInfo = false
    var pokeAt: [(Int, Int, Int)] = []
    var peeks: [(Int, Int)] = []
    var saveDisk: String? = nil
    var autoScroll = false
}

func die(_ s: String) -> Never { FileHandle.standardError.write((s + "\n").data(using: .utf8)!); exit(2) }

func parseArgs() -> Opt {
    var o = Opt()
    var a = Array(CommandLine.arguments.dropFirst())
    func next(_ name: String) -> String { if a.isEmpty { die("missing value for \(name)") }; return a.removeFirst() }
    func split(_ s: String, _ name: String) -> (Int, String) {
        guard let i = s.firstIndex(of: ":"), let f = Int(s[s.startIndex..<i]) else { die("\(name) expects FRAME:VALUE") }
        return (f, String(s[s.index(after: i)...]))
    }
    func num(_ s: String) -> Int {
        if s.hasPrefix("0x") { return Int(s.dropFirst(2), radix: 16) ?? 0 }
        return Int(s) ?? 0
    }
    while !a.isEmpty {
        let k = a.removeFirst()
        switch k {
        case "--rom": o.rom = next(k)
        case "--trdos": o.trdos = next(k)
        case "--frames": o.frames = Int(next(k)) ?? 100
        case "--load": o.loads.append(next(k))
        case "--load-at": o.loadAt.append(split(next(k), k))
        case "--trdos-boot": o.trdosBoot = true
        case "--no-auto-trdos": o.autoTrdos = false; o.explicit.insert(k)
        case "--auto-load": o.autoLoad = true; o.explicit.insert(k)
        case "--no-fast-load": o.fastLoad = false; o.explicit.insert(k)
        case "--no-kempston": o.kempston = false; o.explicit.insert(k)
        case "--issue2": o.issue3 = false; o.explicit.insert(k)
        case "--no-auto-tape": o.autoTape = false; o.explicit.insert(k)
        case "--no-fast-save": o.fastSave = false; o.explicit.insert(k)
        case "--record": o.record = true
        case "--save-tape": o.saveTape = next(k)
        case "--play-at": o.playAt.append(Int(next(k)) ?? 0)
        case "--tape-sound": o.tapeSound = true; o.explicit.insert(k)
        case "--type": o.types.append(split(next(k), k))
        case "--hold": o.hold = Int(next(k)) ?? 4
        case "--gap": o.gap = Int(next(k)) ?? 3
        case "--shot": o.shots.append(split(next(k), k))
        case "--shot-every": let (n, p) = split(next(k), k); o.shotEvery = (n, p)
        case "--text": let v = next(k); o.texts.append(v == "end" ? -1 : (Int(v) ?? -1))
        case "--text-every": o.textEvery = Int(next(k)) ?? 0
        case "--stop-on": o.stopOn = next(k)
        case "--wav": o.wav = next(k)
        case "--save-z80": o.saveZ80.append(split(next(k), k))
        case "--save-state": o.saveState.append(split(next(k), k))
        case "--poke": let v = next(k).split(separator: "=").map(String.init); if v.count == 2 { o.pokes.append((num(v[0]), num(v[1]))) }
        case "--border-trace": o.borderTrace = Int(next(k)) ?? 0
        case "--tape-info": o.tapeInfo = true
        case "--auto-scroll": o.autoScroll = true
        case "--save-disk": o.saveDisk = next(k)
        case "--peek":
            let v = next(k).split(separator: ":").map(String.init)
            o.peeks.append((num(v[0]), v.count > 1 ? num(v[1]) : 1))
        case "--poke-at":
            let (f, rest) = split(next(k), k)
            let v = rest.split(separator: "=").map(String.init)
            if v.count == 2 { o.pokeAt.append((f, num(v[0]), num(v[1]))) }
        case "--quiet": o.quiet = true
        case "-h", "--help": print(usage); exit(0)
        default: die("unknown option \(k)\n" + usage)
        }
    }
    return o
}

// MARK: keyboard

// (row, bit) of each key
let keyTable: [Character: (Int, Int)] = {
    var t: [Character: (Int, Int)] = [:]
    let rows: [[Character]] = [
        ["\u{1}", "Z", "X", "C", "V"], ["A", "S", "D", "F", "G"], ["Q", "W", "E", "R", "T"],
        ["1", "2", "3", "4", "5"], ["0", "9", "8", "7", "6"], ["P", "O", "I", "U", "Y"],
        ["\u{2}", "L", "K", "J", "H"], ["\u{3}", "\u{4}", "M", "N", "B"],
    ]
    for (r, row) in rows.enumerated() { for (b, c) in row.enumerated() { t[c] = (r, b) } }
    return t
}()
let capsKey = keyTable["\u{1}"]!, enterKey = keyTable["\u{2}"]!, spaceKey = keyTable["\u{3}"]!, symKey = keyTable["\u{4}"]!
let symChars: [Character: Character] = [
    "\"": "P", ",": "N", ".": "M", ";": "O", ":": "Z", "+": "K", "-": "J", "*": "B", "/": "V", "=": "L",
    "<": "R", ">": "T", "(": "8", ")": "9", "$": "4", "#": "3", "!": "1", "@": "2", "%": "5", "&": "6",
    "'": "7", "_": "0", "?": "C", "^": "H",
]

func keyByName(_ n: String) -> (Int, Int)? {
    switch n.uppercased() {
    case "ENTER": return enterKey
    case "SPACE": return spaceKey
    case "CAPS", "CS", "CAPSSHIFT": return capsKey
    case "SYMBOL", "SYM", "SS", "SYMBOLSHIFT": return symKey
    default:
        if n.count == 1, let k = keyTable[Character(n.uppercased())] { return k }
        return nil
    }
}

/// Each element: keys pressed together.
func parseTyping(_ text: String) -> [[(Int, Int)]] {
    var out: [[(Int, Int)]] = []
    for tok in text.split(whereSeparator: { $0 == " " || $0 == "\n" || $0 == "\t" }).map(String.init) {
        if let k = keyByName(tok), tok.count > 1 { out.append([k]); continue }
        let parts = tok.split(separator: "+", omittingEmptySubsequences: false).map(String.init)
        if parts.count >= 2, parts.allSatisfy({ keyByName($0) != nil }) {
            out.append(parts.map { keyByName($0)! }); continue
        }
        for ch in tok {
            if let s = symChars[ch] { out.append([symKey, keyTable[s]!]) }
            else if let k = keyTable[Character(ch.uppercased())] { out.append([k]) }
            else { FileHandle.standardError.write("warning: cannot type '\(ch)'\n".data(using: .utf8)!) }
        }
    }
    return out
}

// MARK: output

let palette: [UInt32] = {
    var p: [UInt32] = []
    for i in 0..<16 {
        let v: UInt32 = i & 8 != 0 ? 255 : 205
        let b: UInt32 = (i & 1) != 0 ? v : 0, r: UInt32 = (i & 2) != 0 ? v : 0, g: UInt32 = (i & 4) != 0 ? v : 0
        p.append(0xFF000000 | (b << 16) | (g << 8) | r)    // RGBA little-endian: R in low byte
    }
    return p
}()

func pngData(_ fb: UnsafePointer<UInt8>) -> Data? {
    let w = Int(ZX_SCREEN_W), h = Int(ZX_SCREEN_H)
    var px = [UInt32](repeating: 0, count: w * h)
    for i in 0..<(w * h) { px[i] = palette[Int(fb[i] & 15)] }
    let cs = CGColorSpaceCreateDeviceRGB()
    let out = NSMutableData()
    let ok: Bool = px.withUnsafeMutableBytes { raw in
        guard let ctx = CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: cs,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
              let img = ctx.makeImage(),
              let dest = CGImageDestinationCreateWithData(out, UTType.png.identifier as CFString, 1, nil)
        else { return false }
        CGImageDestinationAddImage(dest, img, nil)
        return CGImageDestinationFinalize(dest)
    }
    return ok ? out as Data : nil
}

func writePNG(_ fb: UnsafePointer<UInt8>, to path: String) {
    guard let d = pngData(fb), (try? d.write(to: URL(fileURLWithPath: path))) != nil else {
        FileHandle.standardError.write("failed to write \(path)\n".data(using: .utf8)!)
        return
    }
}

func writeWAV(_ samples: [Float], rate: Int, to path: String) {
    var d = Data()
    func u32(_ v: UInt32) { var x = v.littleEndian; d.append(Data(bytes: &x, count: 4)) }
    func u16(_ v: UInt16) { var x = v.littleEndian; d.append(Data(bytes: &x, count: 2)) }
    d.append("RIFF".data(using: .ascii)!); u32(UInt32(36 + samples.count * 2)); d.append("WAVEfmt ".data(using: .ascii)!)
    u32(16); u16(1); u16(1); u32(UInt32(rate)); u32(UInt32(rate * 2)); u16(2); u16(16)
    d.append("data".data(using: .ascii)!); u32(UInt32(samples.count * 2))
    var body = [Int16](repeating: 0, count: samples.count)
    for (i, s) in samples.enumerated() { body[i] = Int16(max(-1, min(1, s)) * 32767) }
    body.withUnsafeBytes { d.append(contentsOf: $0) }
    try? d.write(to: URL(fileURLWithPath: path))
}

/// 32x24 text read off the screen bitmap by matching cells with the ROM font.
func screenText(_ m: OpaquePointer, rom: [UInt8]) -> [String] {
    var font: [[UInt8]] = []
    for c in 0..<96 { font.append(Array(rom[(0x3D00 + c * 8)..<(0x3D00 + c * 8 + 8)])) }
    var lines: [String] = []
    for row in 0..<24 {
        var s = ""
        for col in 0..<32 {
            var cell = [UInt8](repeating: 0, count: 8)
            for l in 0..<8 {
                let y = row * 8 + l
                let addr = 0x4000 | ((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2) | col
                cell[l] = zx_machine_peek(m, UInt16(addr))
            }
            var ch: Character = "?"
            if cell.allSatisfy({ $0 == 0 }) { ch = " " }
            else if let i = font.firstIndex(of: cell) { ch = i == 95 ? "©" : Character(UnicodeScalar(UInt8(32 + i))) }
            else if let i = font.firstIndex(of: cell.map { ~$0 }) { ch = Character(UnicodeScalar(UInt8(32 + i))); ch = ch == " " ? "█" : ch }
            else if cell.allSatisfy({ $0 == 0xFF }) { ch = "█" }
            s.append(ch)
        }
        lines.append(s)
    }
    return lines
}

// MARK: main

let o = parseArgs()
func readFile(_ p: String) -> [UInt8] {
    guard let d = FileManager.default.contents(atPath: p) else { die("cannot read \(p)") }
    return [UInt8](d)
}
let rom = readFile(o.rom)
guard rom.count == 16384 else { die("ROM must be 16384 bytes") }
guard let m = rom.withUnsafeBufferPointer({ zx_machine_create($0.baseAddress) }) else { die("create failed") }
if FileManager.default.fileExists(atPath: o.trdos) {
    let t = readFile(o.trdos)
    _ = t.withUnsafeBufferPointer { zx_machine_load_trdos_rom(m, $0.baseAddress, t.count) }
}
zx_machine_set_audio_rate(m, 48000)
zx_machine_set_fast_load(m, o.fastLoad ? 1 : 0)
zx_machine_set_auto_tape(m, o.autoTape ? 1 : 0)
zx_machine_set_fast_save(m, o.fastSave ? 1 : 0)
if o.record { zx_machine_tape_record(m, 1) }
zx_machine_set_auto_trdos(m, o.autoTrdos ? 1 : 0)
zx_machine_set_auto_load(m, o.autoLoad ? 1 : 0)
zx_machine_set_kempston_enabled(m, o.kempston ? 1 : 0)
zx_machine_set_issue3(m, o.issue3 ? 1 : 0)
zx_machine_set_tape_sound(m, o.tapeSound ? 1 : 0)

func cstr(_ a: [CChar]) -> String { String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self) }

/// Settings given on the command line win over those a .zxstate brings along.
func reapplyExplicitSettings() {
    if o.explicit.contains("--no-fast-load") { zx_machine_set_fast_load(m, 0) }
    if o.explicit.contains("--no-auto-tape") { zx_machine_set_auto_tape(m, 0) }
    if o.explicit.contains("--no-auto-trdos") { zx_machine_set_auto_trdos(m, 0) }
    if o.explicit.contains("--auto-load") { zx_machine_set_auto_load(m, 1) }
    if o.explicit.contains("--no-kempston") { zx_machine_set_kempston_enabled(m, 0) }
    if o.explicit.contains("--issue2") { zx_machine_set_issue3(m, 0) }
    if o.explicit.contains("--tape-sound") { zx_machine_set_tape_sound(m, 1) }
}

nonisolated(unsafe) var stateTitle = "zxrun"
func load(_ path: String) {
    let d = readFile(path)
    var err = [CChar](repeating: 0, count: 256)
    let name = (path as NSString).lastPathComponent
    let isState = path.lowercased().hasSuffix(".zxstate")
    let ok = d.withUnsafeBufferPointer { p -> Int32 in
        isState ? zx_machine_load_state_ex(m, p.baseAddress, d.count, UInt32(ZX_STATE_APPLY_SETTINGS), &err, 256)
                : zx_machine_load_file(m, p.baseAddress, d.count, name, &err, 256)
    }
    let msg = cstr(err)
    if ok == 0 { die("load \(path) failed: \(msg)") }
    if isState { reapplyExplicitSettings() }
    stateTitle = (name as NSString).deletingPathExtension
    if !o.quiet { print("loaded \(path)" + (msg.isEmpty ? "" : " (\(msg))")) }
}
for p in o.loads { load(p) }
if o.trdosBoot { zx_machine_reset_trdos(m) }
for (a, v) in o.pokes { zx_machine_poke(m, UInt16(a), UInt8(v)) }

// key schedule: frame -> list of (key, pressed)
var keyEvents: [Int: [((Int, Int), Bool)]] = [:]
for (f, text) in o.types {
    var t = f
    for combo in parseTyping(text) {
        for k in combo { keyEvents[t, default: []].append((k, true)) }
        for k in combo { keyEvents[t + o.hold, default: []].append((k, false)) }
        t += o.hold + o.gap
    }
    if !o.quiet { print("typing '\(text)' frames \(f)..\(t)") }
}

var audio: [Float] = []
var scratch = [Float](repeating: 0, count: 8192)
let start = Date()
var lastText: [String] = []
var frameDone = 0
var scrollRelease = 0
var stopAt = 0
var prevBorder = -1
for f in 1...max(1, o.frames) {
    for (fr, p) in o.loadAt where fr == f { load(p) }
    for fr in o.playAt where fr == f { if let t = zx_machine_tape(m) { zx_tape_play(t) } }
    for (fr, a, v) in o.pokeAt where fr == f { zx_machine_poke(m, UInt16(a), UInt8(v)) }
    if let evs = keyEvents[f] { for (k, pressed) in evs { zx_machine_key(m, Int32(k.0), Int32(k.1), pressed ? 1 : 0) } }
    if o.autoScroll {
        if scrollRelease > 0 && f >= scrollRelease { zx_machine_key(m, 5, 4, 0); scrollRelease = 0 }
        else if scrollRelease == 0 && f % 3 == 0 && screenText(m, rom: rom)[23].contains("scroll?") {
            zx_machine_key(m, 5, 4, 1); scrollRelease = f + 4
        }
    }
    zx_machine_run_frame(m)
    frameDone = f
    if o.wav != nil {
        let n = zx_machine_audio_read(m, &scratch, scratch.count)
        audio.append(contentsOf: scratch[0..<n])
    } else { _ = zx_machine_audio_read(m, &scratch, scratch.count) }
    let fb = zx_machine_framebuffer(m)!
    for (fr, p) in o.shots where fr == f { writePNG(fb, to: p) }
    if let (n, prefix) = o.shotEvery, f % n == 0 { writePNG(fb, to: "\(prefix)-\(f).png") }
    for (fr, p) in o.saveZ80 where fr == f {
        let n = zx_machine_save_z80(m, nil, 0)
        var buf = [UInt8](repeating: 0, count: n)
        _ = zx_machine_save_z80(m, &buf, n)
        try? Data(buf).write(to: URL(fileURLWithPath: p))
    }
    for (fr, p) in o.saveState where fr == f {
        let png = pngData(fb)
        var buf: [UInt8] = []
        var meta = ZXStateMeta()
        meta.created = UInt64(Date().timeIntervalSince1970)
        stateTitle.withCString { title in
            meta.title = title
            let write = { (thumb: UnsafePointer<UInt8>?, count: Int) in
                meta.thumb = thumb; meta.thumb_len = count; meta.thumb_format = thumb == nil ? 0 : UInt32(ZX_THUMB_PNG)
                let n = zx_machine_save_state(m, &meta, nil, 0)
                buf = [UInt8](repeating: 0, count: n)
                if n > 0 { _ = zx_machine_save_state(m, &meta, &buf, n) }
            }
            if let png { png.withUnsafeBytes { write($0.bindMemory(to: UInt8.self).baseAddress, png.count) } } else { write(nil, 0) }
        }
        if buf.isEmpty || (try? Data(buf).write(to: URL(fileURLWithPath: p))) == nil { die("could not save state to \(p)") }
        if !o.quiet { print("saved state \(p) (\(buf.count) bytes) after frame \(f)") }
    }
    if o.texts.contains(f) {
        print("--- screen text at frame \(f) ---")
        for l in screenText(m, rom: rom) { print(l) }
    }
    if o.textEvery > 0, f % o.textEvery == 0 {
        let t = screenText(m, rom: rom)
        if t != lastText { print("--- screen text at frame \(f) ---"); for l in t { print(l) }; lastText = t }
    }
    if let bt = o.borderTrace, f >= bt {
        let b = Int(zx_machine_border(m)); if b != prevBorder { print("frame \(f): border \(b)"); prevBorder = b }
    }
    if stopAt > 0, f >= stopAt { break }
    if let s = o.stopOn, stopAt == 0, f % 5 == 0 {
        let t = screenText(m, rom: rom)
        if t.joined(separator: "\n").contains(s) { stopAt = f + 25; print("stop-on text found at frame \(f)") }
    }
}
let dt = Date().timeIntervalSince(start)
if o.texts.contains(-1) {
    print("--- screen text at end (frame \(frameDone)) ---")
    for l in screenText(m, rom: rom) { print(l) }
}
for (a, n) in o.peeks {
    print(String(format: "%04X:", a) + (0..<n).map { String(format: " %02X", zx_machine_peek(m, UInt16((a + $0) & 0xFFFF))) }.joined())
}
if let p = o.saveDisk, let b = zx_machine_beta(m) {
    let n = zx_beta_export_trd(b, 0, nil, 0)
    var buf = [UInt8](repeating: 0, count: n)
    _ = zx_beta_export_trd(b, 0, &buf, n)
    try? Data(buf).write(to: URL(fileURLWithPath: p))
    print("disk A exported (\(n) bytes), dirty=\(zx_beta_is_dirty(b, 0))")
}
if o.tapeInfo, let t = zx_machine_tape(m) {
    let n = Int(zx_tape_block_count(t))
    for i in 0..<n { print("block \(i): \(String(cString: zx_tape_block_desc(t, Int32(i))))") }
    print("current block \(zx_tape_current_block(t)), playing \(zx_tape_is_playing(t)), at end \(zx_tape_at_end(t))")
}
let recordedBlocks = Int(zx_machine_recorded_block_count(m))
if o.saveTape != nil || o.record {
    let n = recordedBlocks
    for i in 0..<n { print("recorded block \(i): \(String(cString: zx_machine_recorded_block_desc(m, Int32(i))))") }
}
if let path = o.saveTape {
    let fmt: ZXTapeFormat = path.lowercased().hasSuffix(".tzx") ? ZX_TAPE_TZX : ZX_TAPE_TAP
    var err = [CChar](repeating: 0, count: 256)
    let need = zx_machine_export_recorded(m, fmt, nil, 0, &err, err.count)
    if need == 0 { die("--save-tape: " + String(decoding: err.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)) }
    var buf = [UInt8](repeating: 0, count: need)
    _ = zx_machine_export_recorded(m, fmt, &buf, need, &err, err.count)
    do { try Data(buf).write(to: URL(fileURLWithPath: path)) } catch { die("--save-tape: cannot write \(path)") }
    print("recorded tape written to \(path) (\(need) bytes, \(recordedBlocks) blocks)")
}
if let w = o.wav { writeWAV(audio, rate: 48000, to: w) }
if !o.quiet {
    let emu = Double(frameDone) * Double(ZX_TSTATES_PER_FRAME) / Double(ZX_CPU_CLOCK)
    print(String(format: "%d frames in %.2fs (%.1fx real time), border=%d, pc=%04X", frameDone, dt, emu / max(dt, 1e-9),
                 zx_machine_border(m), zx_machine_pc(m)))
}
zx_machine_free(m)
