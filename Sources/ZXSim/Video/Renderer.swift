import AppKit
import Metal
import MetalKit
import QuartzCore
import ZXMachine

/// Metal renderer. Raw path: index texture -> palette -> drawable. CRT path:
/// frame pass (per emulated frame) -> blend -> bloom blur -> display pass (per refresh).
@MainActor
final class Renderer: NSObject, MTKViewDelegate {
    let device: MTLDevice
    private let queue: MTLCommandQueue
    private let mailbox: FrameMailbox

    var settings = CRTSettings() { didSet { if settings.palette != oldValue.palette { paletteCache = nil } } }
    var frameBlending = true
    /// Screen glare (bloom + brightness-dependent beam widening). See AppPrefs.glare.
    var glare = true
    private var bloomOn: Bool { glare && settings.bloom > 0.001 }
    var aspectCorrection = true
    private(set) var crtAvailable = false
    private(set) var shaderStatus = "not compiled"

    private var rawPipe: MTLRenderPipelineState?
    private var framePipe: MTLRenderPipelineState?
    private var blendPipe: MTLRenderPipelineState?
    private var blurPipe: MTLRenderPipelineState?
    private var displayPipe: MTLRenderPipelineState?
    private var rawPipeFmt: MTLPixelFormat = .invalid
    private var displayFmt: MTLPixelFormat = .invalid

    private let W = FrameMailbox.width, H = FrameMailbox.height
    private var idxTex: [MTLTexture] = []
    private var idxCursor = 0
    private var phos: [MTLTexture] = []
    private var phosCur = 0
    private var havePhos = false
    private var havePrev = false
    private var blendTex: MTLTexture!
    private var bloomA: MTLTexture!
    private var bloomB: MTLTexture!
    private var blackTex: MTLTexture!
    private let inflight = DispatchSemaphore(value: 3)

    private var lastSeq: UInt64 = 0
    private var tsCur = 0.0, tsPrev = 0.0
    private let startTime = CACurrentMediaTime()
    private var paletteCache: [SIMD4<Float>]?

    // Snapshot support (env ZXSIM_SNAPSHOT=/path.png [ZXSIM_SNAPSHOT_AFTER=seconds]).
    private var snapshotPath: String?
    private var snapshotAt: Double = 0
    private var snapshotDone = false
    var onSnapshotSaved: (() -> Void)?

    // Stats
    private(set) var dtMin = 1.0, dtMax = 0.0, alphaMin: Float = 1, alphaMax: Float = 0
    func resetDebug() { dtMin = 1; dtMax = 0; alphaMin = 1; alphaMax = 0 }
    private(set) var displayFPS = 0.0
    private var fpsCount = 0
    private var fpsStart = CACurrentMediaTime()

    init?(view: MTKView, mailbox: FrameMailbox) {
        guard let dev = MTLCreateSystemDefaultDevice(), let q = dev.makeCommandQueue() else { return nil }
        device = dev; queue = q; self.mailbox = mailbox
        super.init()
        view.device = dev
        view.colorPixelFormat = .bgra8Unorm_srgb
        view.framebufferOnly = true
        view.isPaused = false
        view.enableSetNeedsDisplay = false
        view.delegate = self
        displayFmt = view.colorPixelFormat
        makeTextures()
        buildPipelines()
        let env = ProcessInfo.processInfo.environment
        if let p = env["ZXSIM_SNAPSHOT"] {
            snapshotPath = p
            snapshotAt = CACurrentMediaTime() + (Double(env["ZXSIM_SNAPSHOT_AFTER"] ?? "") ?? 2.0)
        }
    }

    // MARK: Setup

    private var unified: Bool { device.hasUnifiedMemory }

    private func tex(_ w: Int, _ h: Int, _ fmt: MTLPixelFormat, cpu: Bool, rt: Bool) -> MTLTexture {
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: fmt, width: w, height: h, mipmapped: false)
        d.usage = rt ? [.shaderRead, .renderTarget] : [.shaderRead]
        d.storageMode = cpu ? (unified ? .shared : .managed) : .private
        return device.makeTexture(descriptor: d)!
    }

    private func makeTextures() {
        idxTex = (0..<3).map { _ in tex(W, H, .r8Uint, cpu: true, rt: false) }
        phos = (0..<3).map { _ in tex(W, H, .rgba16Float, cpu: false, rt: true) }
        blendTex = tex(W, H, .rgba16Float, cpu: false, rt: true)
        bloomA = tex(W / 2, H / 2, .rgba16Float, cpu: false, rt: true)
        bloomB = tex(W / 2, H / 2, .rgba16Float, cpu: false, rt: true)
        // 1x1 black texture (bloom disabled path); zero-filled by upload.
        blackTex = tex(1, 1, .rgba16Float, cpu: true, rt: false)
        var zero = [UInt16](repeating: 0, count: 4)
        blackTex.replace(region: MTLRegionMake2D(0, 0, 1, 1), mipmapLevel: 0, withBytes: &zero, bytesPerRow: 8)
        // Private textures start undefined; clear them once so no NaN can leak in.
        if let cb = queue.makeCommandBuffer() {
            for t in phos + [blendTex!, bloomA!, bloomB!] {
                let rpd = MTLRenderPassDescriptor()
                rpd.colorAttachments[0].texture = t
                rpd.colorAttachments[0].loadAction = .clear
                rpd.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1)
                rpd.colorAttachments[0].storeAction = .store
                cb.makeRenderCommandEncoder(descriptor: rpd)?.endEncoding()
            }
            cb.commit(); cb.waitUntilCompleted()
        }
    }

    private func pipeline(_ lib: MTLLibrary, _ vs: String, _ fs: String, _ fmt: MTLPixelFormat) -> MTLRenderPipelineState? {
        let d = MTLRenderPipelineDescriptor()
        d.vertexFunction = lib.makeFunction(name: vs)
        d.fragmentFunction = lib.makeFunction(name: fs)
        d.colorAttachments[0].pixelFormat = fmt
        do { return try device.makeRenderPipelineState(descriptor: d) } catch {
            logErr("pipeline \(fs) failed: \(error)"); return nil
        }
    }

    private func buildPipelines() {
        do {
            let lib = try device.makeLibrary(source: RawShader.source, options: nil)
            rawPipe = pipeline(lib, "raw_vs", "raw_fs", displayFmt)
        } catch { logErr("raw shader compile failed: \(error)") }

        guard let url = ResourceLocator.url("CRT.metal"), let src = try? String(contentsOf: url, encoding: .utf8) else {
            shaderStatus = "CRT.metal not found"; logErr("CRT.metal not found; using raw path"); return
        }
        do {
            let lib = try device.makeLibrary(source: src, options: nil)
            framePipe = pipeline(lib, "fs_vs", "frame_fs", .rgba16Float)
            blendPipe = pipeline(lib, "fs_vs", "blend_fs", .rgba16Float)
            blurPipe = pipeline(lib, "fs_vs", "blur_fs", .rgba16Float)
            displayPipe = pipeline(lib, "fs_vs", "display_fs", displayFmt)
            crtAvailable = framePipe != nil && blendPipe != nil && blurPipe != nil && displayPipe != nil
            shaderStatus = crtAvailable ? "CRT shader OK" : "CRT pipeline creation failed"
        } catch {
            shaderStatus = "CRT shader compile failed"
            logErr("CRT.metal compile failed, falling back to raw path:\n\(error)")
        }
    }

    // MARK: MTKViewDelegate

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    private func palette() -> [SIMD4<Float>] {
        if let p = paletteCache { return p }
        let p = Palette.table(settings.palette); paletteCache = p; return p
    }

    private func displayRect(_ w: Int, _ h: Int) -> SIMD4<Float> {
        let par: Float = aspectCorrection ? 1.0546 : 1.0
        let aspect = Float(W) * par / Float(H)
        let dw = Float(w), dh = Float(h)
        var rw = dw, rh = dh
        if dw / dh > aspect { rw = dh * aspect } else { rh = dw / aspect }
        return SIMD4((dw - rw) / 2, (dh - rh) / 2, rw, rh)
    }

    private func makeUniforms(rect: SIMD4<Float>, alpha: Float, firstFrame: Bool) -> [Float] {
        let s = settings
        // Gaussian low-pass whose -3 dB point is `bw`:  sigma_t = sqrt(ln2) / (2 pi bw);
        // in pixels: x pixelClock (7 MHz).
        func sigma(_ bwMHz: Float) -> Float { sqrt(Float(M_LN2)) / (2 * .pi * max(bwMHz, 0.05)) * 7.0 }
        return [
            s.palEnabled ? 1 : 0, sigma(s.chromaBandwidthMHz), sigma(s.lumaBandwidthMHz), s.delayLine,
            firstFrame ? 0 : s.phosphorDecay, s.crtGamma, s.saturation, s.brightness,
            s.scanlines, s.beamMin, s.beamMax, s.hSpot,
            Float(s.maskType.rawValue), s.maskStrength, s.maskScale, glare ? s.bloom : 0,
            s.curvature, s.corner, s.vignette, s.noise,
            s.jitter, s.hum, Float(CACurrentMediaTime() - startTime), alpha,
            rect.x, rect.y, rect.z, rect.w,
            s.bloomRadius, Float(W), Float(H), glare ? 1 : 0,
        ]
    }

    private func encode(_ cb: MTLCommandBuffer, target: MTLTexture, pipe: MTLRenderPipelineState,
                        textures: [MTLTexture], _ setup: (MTLRenderCommandEncoder) -> Void) {
        let rpd = MTLRenderPassDescriptor()
        rpd.colorAttachments[0].texture = target
        rpd.colorAttachments[0].loadAction = .dontCare
        rpd.colorAttachments[0].storeAction = .store
        guard let enc = cb.makeRenderCommandEncoder(descriptor: rpd) else { return }
        enc.setRenderPipelineState(pipe)
        for (i, t) in textures.enumerated() { enc.setFragmentTexture(t, index: i) }
        setup(enc)
        enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        enc.endEncoding()
    }

    func draw(in view: MTKView) {
        guard let drawable = view.currentDrawable else { return }
        guard inflight.wait(timeout: .now()) == .success else { return }
        guard let cb = queue.makeCommandBuffer() else { inflight.signal(); return }
        let sem = inflight
        cb.addCompletedHandler { _ in sem.signal() }

        let now = CACurrentMediaTime()
        let dtex = drawable.texture
        let rect = displayRect(dtex.width, dtex.height)

        // Upload the newest frame (if any).
        var isNew = false
        if let f = mailbox.latest() {
            if f.seq != lastSeq {
                isNew = true; lastSeq = f.seq
                idxCursor = (idxCursor + 1) % 3
                idxTex[idxCursor].replace(region: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0, withBytes: f.data, bytesPerRow: W)
                tsPrev = tsCur; tsCur = f.timestamp
                if tsPrev > 0 { dtMin = min(dtMin, tsCur - tsPrev); dtMax = max(dtMax, tsCur - tsPrev) }
            }
        } else {
            // Nothing to show yet.
            let rpd = MTLRenderPassDescriptor()
            rpd.colorAttachments[0].texture = dtex
            rpd.colorAttachments[0].loadAction = .clear
            rpd.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1)
            rpd.colorAttachments[0].storeAction = .store
            cb.makeRenderCommandEncoder(descriptor: rpd)?.endEncoding()
            cb.present(drawable); cb.commit(); return
        }

        let useCRT = crtAvailable && settings.preset != .raw
        let pal = palette()
        if !useCRT {
            havePhos = false; havePrev = false
            encodeRaw(cb, target: dtex, rect: rect, pal: pal)
        } else {
            encodeCRT(cb, target: dtex, rect: rect, pal: pal, isNew: isNew, now: now)
        }
        maybeSnapshot(cb, rect: rect, pal: pal, useCRT: useCRT, isNew: isNew, now: now, size: (dtex.width, dtex.height))
        cb.present(drawable)
        cb.commit()

        fpsCount += 1
        if now - fpsStart >= 1 { displayFPS = Double(fpsCount) / (now - fpsStart); fpsCount = 0; fpsStart = now }
    }

    private func encodeRaw(_ cb: MTLCommandBuffer, target: MTLTexture, rect: SIMD4<Float>, pal: [SIMD4<Float>]) {
        guard let pipe = rawPipe else { return }
        let ru: [Float] = [rect.x, rect.y, rect.z, rect.w, Float(W), Float(H)]
        let idx = idxTex[idxCursor]
        encode(cb, target: target, pipe: pipe, textures: [idx]) { enc in
            enc.setFragmentBytes(ru, length: ru.count * 4, index: 0)
            enc.setFragmentBytes(pal, length: pal.count * MemoryLayout<SIMD4<Float>>.stride, index: 1)
        }
    }

    private func blendAlpha(now: Double) -> Float {
        guard frameBlending, havePrev else { return 1 }
        let dt = tsCur - tsPrev
        guard dt > 0.004, dt < 0.06 else { return 1 }
        let v = now - dt - 0.002          // present one frame behind so both frames exist
        return Float(min(max((v - tsPrev) / dt, 0), 1))
    }

    private func encodeCRT(_ cb: MTLCommandBuffer, target: MTLTexture, rect: SIMD4<Float>, pal: [SIMD4<Float>],
                           isNew: Bool, now: Double) {
        guard let framePipe, let blendPipe, let blurPipe, let displayPipe else { return }
        var prevIdx = phosCur
        if isNew || !havePhos {
            let next = (phosCur + 1) % 3
            let first = !havePhos
            let u = makeUniforms(rect: rect, alpha: 1, firstFrame: first)
            let idx = idxTex[idxCursor]
            let prevTex = phos[phosCur]
            encode(cb, target: phos[next], pipe: framePipe, textures: [idx, prevTex]) { enc in
                enc.setFragmentBytes(u, length: u.count * 4, index: 0)
                enc.setFragmentBytes(pal, length: pal.count * MemoryLayout<SIMD4<Float>>.stride, index: 1)
            }
            prevIdx = phosCur
            phosCur = next
            havePrev = havePhos            // there is a previous persisted frame only if phos was valid
            havePhos = true
        } else {
            prevIdx = (phosCur + 2) % 3     // the frame before the current one
        }
        let curTex = phos[phosCur]
        let prevTex = havePrev ? phos[prevIdx] : curTex
        let alpha = havePrev ? blendAlpha(now: now) : 1
        alphaMin = min(alphaMin, alpha); alphaMax = max(alphaMax, alpha)
        let u = makeUniforms(rect: rect, alpha: alpha, firstFrame: false)

        encode(cb, target: blendTex, pipe: blendPipe, textures: [prevTex, curTex]) { enc in
            enc.setFragmentBytes(u, length: u.count * 4, index: 0)
        }
        var bloomTex: MTLTexture = blackTex
        if bloomOn {
            let step = settings.bloomRadius
            let hx = SIMD4<Float>(step / Float(W), 0, 1 / Float(bloomA.width), 1 / Float(bloomA.height))
            let vy = SIMD4<Float>(0, step / Float(H), 1 / Float(bloomB.width), 1 / Float(bloomB.height))
            encode(cb, target: bloomA, pipe: blurPipe, textures: [blendTex]) { enc in
                var d = hx; enc.setFragmentBytes(&d, length: 16, index: 0)
            }
            encode(cb, target: bloomB, pipe: blurPipe, textures: [bloomA]) { enc in
                var d = vy; enc.setFragmentBytes(&d, length: 16, index: 0)
            }
            bloomTex = bloomB
        }
        encode(cb, target: target, pipe: displayPipe, textures: [blendTex, bloomTex]) { enc in
            enc.setFragmentBytes(u, length: u.count * 4, index: 0)
        }
    }

    // MARK: Snapshot (testing aid)

    private func maybeSnapshot(_ cb: MTLCommandBuffer, rect: SIMD4<Float>, pal: [SIMD4<Float>], useCRT: Bool,
                               isNew: Bool, now: Double, size: (Int, Int)) {
        guard let path = snapshotPath, !snapshotDone, now >= snapshotAt else { return }
        snapshotDone = true
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: displayFmt, width: size.0, height: size.1, mipmapped: false)
        d.usage = [.renderTarget, .shaderRead]
        d.storageMode = unified ? .shared : .managed
        guard let t = device.makeTexture(descriptor: d) else { return }
        if useCRT, let displayPipe {
            let u = makeUniforms(rect: rect, alpha: 1, firstFrame: false)
            var bloomTex: MTLTexture = blackTex
            if bloomOn { bloomTex = bloomB }
            encode(cb, target: t, pipe: displayPipe, textures: [blendTex, bloomTex]) { enc in
                enc.setFragmentBytes(u, length: u.count * 4, index: 0)
            }
        } else {
            encodeRaw(cb, target: t, rect: rect, pal: pal)
        }
        if !unified, let blit = cb.makeBlitCommandEncoder() { blit.synchronize(resource: t); blit.endEncoding() }
        nonisolated(unsafe) let tex = t
        let w = size.0, h = size.1
        cb.addCompletedHandler { _ in
            var bytes = [UInt8](repeating: 0, count: w * h * 4)
            tex.getBytes(&bytes, bytesPerRow: w * 4, from: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0)
            // BGRA -> RGBA
            for i in stride(from: 0, to: bytes.count, by: 4) { bytes.swapAt(i, i + 2) }
            let cs = CGColorSpace(name: CGColorSpace.sRGB)!
            let ctx = bytes.withUnsafeMutableBytes {
                CGContext(data: $0.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4, space: cs,
                          bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            }
            if let img = ctx?.makeImage() {
                let rep = NSBitmapImageRep(cgImage: img)
                if let png = rep.representation(using: .png, properties: [:]) {
                    try? png.write(to: URL(fileURLWithPath: path))
                    logErr("snapshot written to \(path) (\(w)x\(h))")
                }
            }
            DispatchQueue.main.async { MainActor.assumeIsolated { self.onSnapshotSaved?() } }
        }
    }
}
