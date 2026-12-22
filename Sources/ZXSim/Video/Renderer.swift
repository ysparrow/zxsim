import AppKit
import Metal
import MetalKit
import QuartzCore

/// GPU time of the command buffers since the last `take` (ZXSIM_DEBUG).
final class GPUTimes: @unchecked Sendable {
    private let lock = UnfairLock()
    private var sum = 0.0, count = 0
    func add(_ t: Double) { lock.withLock { sum += t; count += 1 } }
    func take() -> Double {
        lock.withLock {
            defer { sum = 0; count = 0 }
            return count > 0 ? sum / Double(count) : 0
        }
    }
}

/// Metal renderer. Raw path: index texture -> palette -> drawable. CRT path:
/// frame pass (per emulated frame) -> blend -> bloom blur -> display pass (per refresh).
@MainActor
final class Renderer: NSObject, MTKViewDelegate {
    let device: MTLDevice
    private let queue: MTLCommandQueue
    private let mailbox: FrameMailbox

    var settings = CRTSettings() { didSet { if settings.palette != oldValue.palette { paletteCache = nil } } }
    /// Palette of a machine other than the Spectrum (size a power of two, at most 512).
    var paletteProvider: ((FrameFormat) -> [SIMD4<Float>]?)? { didSet { paletteCache = nil } }
    /// Source lines hidden at the top and at the bottom, per machine.
    var cropLines: [MachineKind: Int] = [:]
    var frameBlending = true
    /// Screen glare (bloom + brightness-dependent beam widening). See AppPrefs.glare.
    var glare = true
    private var bloomOn: Bool { glare && settings.bloom > 0.001 }
    var aspectCorrection = true
    /// The television around the picture; nil: the picture fills the view.
    var skin: Skin? {
        didSet {
            guard skin != oldValue else { return }
            skinTexture = skin?.imageURL.flatMap { SkinTexture.load($0, device: device, queue: queue) }
            if let skin, skinTexture == nil { logErr("cannot load the skin \(skin.id)") }
        }
    }
    private var skinTexture: MTLTexture?
    private var skinPipe: MTLRenderPipelineState?
    private(set) var crtAvailable = false
    private(set) var shaderStatus = "not compiled"

    private var rawPipe: MTLRenderPipelineState?
    private var framePipe: MTLRenderPipelineState?
    private var nesFramePipe: MTLRenderPipelineState?
    private var nesTables: [Int: MTLBuffer] = [:]          // signal table per region
    private var nesKernels: (key: [Float], kernels: NESComposite.Kernels)?
    private var blendPipe: MTLRenderPipelineState?
    private var blurPipe: MTLRenderPipelineState?
    private var displayPipe: MTLRenderPipelineState?
    private var wideDisplayPipe: MTLRenderPipelineState?    // for hScale > 1
    private var activeDisplayPipe: MTLRenderPipelineState? { hScale == 1 ? displayPipe : wideDisplayPipe }
    private var rawPipeFmt: MTLPixelFormat = .invalid
    private var displayFmt: MTLPixelFormat = .invalid

    /// Geometry of the frame in the textures; they are rebuilt when it changes.
    private var format = FrameFormat.spectrum
    private var signalPhase = FrameSignalPhase()      // of the newest frame, for signal-level frame passes
    /// Source size: the index texture.
    private var W: Int { format.width }
    private var H: Int { format.height }
    /// Processed size (persisted and blended textures) is `hScale` times as wide.
    private var hScale: Int { format.kind == .nes ? 2 : 1 }
    private var PW: Int { W * hScale }
    private var cropY: Int { min(max(cropLines[format.kind] ?? 0, 0), H / 4) }
    private var blending = true
    private var displayHz = 60.0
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
    private var paletteCache: PaletteData?

    private struct PaletteData {
        let colours: [SIMD4<Float>]
        /// Used when the palette is over the 4 KB setFragmentBytes limit. Never modified after creation,
        /// so frames in flight keep a consistent copy.
        let buffer: MTLBuffer?
        let format: FrameFormat
    }

    // Snapshot support (env ZXSIM_SNAPSHOT=/path.png [ZXSIM_SNAPSHOT_AFTER=seconds]).
    private var snapshotPath: String?
    private var snapshotAt: Double = 0
    private var snapshotDone = false
    var onSnapshotSaved: (() -> Void)?

    // Stats
    let gpuTimes = GPUTimes()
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
        let idxFormat: MTLPixelFormat = format.bytesPerPixel == 2 ? .r16Uint : .r8Uint
        idxTex = (0..<3).map { _ in tex(W, H, idxFormat, cpu: true, rt: false) }
        phos = (0..<3).map { _ in tex(PW, H, .rgba16Float, cpu: false, rt: true) }
        blendTex = tex(PW, H, .rgba16Float, cpu: false, rt: true)
        bloomA = tex(PW / 2, H / 2, .rgba16Float, cpu: false, rt: true)
        bloomB = tex(PW / 2, H / 2, .rgba16Float, cpu: false, rt: true)
        idxCursor = 0; phosCur = 0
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

    private func pipeline(_ lib: MTLLibrary, _ vs: String, _ fs: String, _ fmt: MTLPixelFormat,
                          constants: MTLFunctionConstantValues? = nil, blended: Bool = false) -> MTLRenderPipelineState? {
        let d = MTLRenderPipelineDescriptor()
        d.vertexFunction = lib.makeFunction(name: vs)
        if let constants {
            d.fragmentFunction = try? lib.makeFunction(name: fs, constantValues: constants)
        } else {
            d.fragmentFunction = lib.makeFunction(name: fs)
        }
        d.colorAttachments[0].pixelFormat = fmt
        if blended {                                    // premultiplied source over
            d.colorAttachments[0].isBlendingEnabled = true
            d.colorAttachments[0].sourceRGBBlendFactor = .one
            d.colorAttachments[0].sourceAlphaBlendFactor = .one
            d.colorAttachments[0].destinationRGBBlendFactor = .oneMinusSourceAlpha
            d.colorAttachments[0].destinationAlphaBlendFactor = .oneMinusSourceAlpha
        }
        do { return try device.makeRenderPipelineState(descriptor: d) } catch {
            logErr("pipeline \(fs) failed: \(error)"); return nil
        }
    }

    private func buildPipelines() {
        do {
            let lib = try device.makeLibrary(source: RawShader.source, options: nil)
            rawPipe = pipeline(lib, "raw_vs", "raw_fs", displayFmt)
            skinPipe = pipeline(lib, "skin_vs", "skin_fs", displayFmt, blended: true)
        } catch { logErr("raw shader compile failed: \(error)") }

        guard let url = ResourceLocator.url("CRT.metal"), let src = try? String(contentsOf: url, encoding: .utf8) else {
            shaderStatus = "CRT.metal not found"; logErr("CRT.metal not found; using raw path"); return
        }
        do {
            let lib = try device.makeLibrary(source: src, options: nil)
            framePipe = pipeline(lib, "fs_vs", "frame_fs", .rgba16Float)
            nesFramePipe = pipeline(lib, "fs_vs", "nes_frame_fs", .rgba16Float)
            blendPipe = pipeline(lib, "fs_vs", "blend_fs", .rgba16Float)
            blurPipe = pipeline(lib, "fs_vs", "blur_fs", .rgba16Float)
            func display(wide: Bool) -> MTLRenderPipelineState? {
                var wide = wide
                let c = MTLFunctionConstantValues()
                c.setConstantValue(&wide, type: .bool, index: 0)
                return pipeline(lib, "fs_vs", "display_fs", displayFmt, constants: c)
            }
            displayPipe = display(wide: false)
            wideDisplayPipe = display(wide: true)
            crtAvailable = framePipe != nil && nesFramePipe != nil && blendPipe != nil && blurPipe != nil && displayPipe != nil && wideDisplayPipe != nil
            shaderStatus = crtAvailable ? "CRT shader OK" : "CRT pipeline creation failed"
        } catch {
            shaderStatus = "CRT shader compile failed"
            logErr("CRT.metal compile failed, falling back to raw path:\n\(error)")
        }
    }

    // MARK: MTKViewDelegate

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    /// New textures and no history: the machine (or its geometry) changed.
    private func setFormat(_ f: FrameFormat) {
        format = f
        havePhos = false; havePrev = false
        tsCur = 0; tsPrev = 0
        blending = true
        makeTextures()
    }

    private func palette() -> PaletteData {
        if let p = paletteCache, p.format == format { return p }
        let colours: [SIMD4<Float>]
        if format.kind == .spectrum {
            colours = Palette.table(settings.palette)
        } else {
            // Without a provider: greys by the NES level bits.
            colours = paletteProvider?(format) ?? (0..<512).map { i in
                let v = Float((i >> 4) & 3) / 3
                return SIMD4(v, v, v, 1)
            }
        }
        let length = colours.count * MemoryLayout<SIMD4<Float>>.stride
        let buffer = length > 4096 ? device.makeBuffer(bytes: colours, length: length, options: .storageModeShared) : nil
        let p = PaletteData(colours: colours, buffer: buffer, format: format)
        paletteCache = p
        return p
    }

    private func bind(_ pal: PaletteData, _ enc: MTLRenderCommandEncoder, index: Int) {
        if let b = pal.buffer {
            enc.setFragmentBuffer(b, offset: 0, index: index)
        } else {
            enc.setFragmentBytes(pal.colours, length: pal.colours.count * MemoryLayout<SIMD4<Float>>.stride, index: index)
        }
    }

    private func displayRect(_ w: Int, _ h: Int) -> SIMD4<Float> {
        let par: Float = aspectCorrection ? format.pixelAspect : 1.0
        let aspect = Float(W) * par / Float(H - 2 * cropY)
        let size = SIMD2(Float(w), Float(h))
        let area = drawnSkin?.layout(in: size).glass ?? SIMD4(0, 0, size.x, size.y)
        let dw = area.z, dh = area.w
        var rw = dw, rh = dh
        if dw / dh > aspect { rw = dh * aspect } else { rh = dw / aspect }
        return SIMD4(area.x + (dw - rw) / 2, area.y + (dh - rh) / 2, rw, rh)
    }

    /// The skin, if it can be drawn.
    private var drawnSkin: Skin? { skinTexture != nil && skinPipe != nil ? skin : nil }

    /// Draws the skin over the finished picture.
    private func encodeSkin(_ cb: MTLCommandBuffer, target: MTLTexture) {
        guard let skin = drawnSkin, let skinPipe else { return }
        let size = SIMD2(Float(target.width), Float(target.height))
        var frame = skin.layout(in: size).frame / SIMD4(size.x, size.y, size.x, size.y)
        let rpd = MTLRenderPassDescriptor()
        rpd.colorAttachments[0].texture = target
        rpd.colorAttachments[0].loadAction = .load
        rpd.colorAttachments[0].storeAction = .store
        guard let enc = cb.makeRenderCommandEncoder(descriptor: rpd) else { return }
        enc.setRenderPipelineState(skinPipe)
        enc.setVertexBytes(&frame, length: 16, index: 0)
        enc.setFragmentTexture(skinTexture, index: 0)
        enc.drawPrimitives(type: .triangleStrip, vertexStart: 0, vertexCount: 4)
        enc.endEncoding()
    }

    private func makeUniforms(rect: SIMD4<Float>, alpha: Float, firstFrame: Bool) -> [Float] {
        let s = settings
        // Gaussian low-pass whose -3 dB point is `bw`:  sigma_t = sqrt(ln2) / (2 pi bw);
        // in pixels: x pixelClock (7 MHz).
        func sigma(_ bwMHz: Float) -> Float { sqrt(Float(M_LN2)) / (2 * .pi * max(bwMHz, 0.05)) * 7.0 }
        // Horizontal beam loop: 2 texels at the source resolution; with a wider processed
        // image about 3 sigma (widest beam), at most 6.
        let widest = max(s.hSpot * (glare ? 1.6 : 1), 0.05) * Float(hScale)
        let hRadius: Float = hScale == 1 ? 2 : min(max((2.5 * widest).rounded(.up), 2), 6)
        let mask = Float(palette().colours.count - 1)
        return [
            // The composite model (frame_fs: the Spectrum's PAL; nes_frame_fs: the NES's signal).
            s.palEnabled ? 1 : 0, sigma(s.chromaBandwidthMHz), sigma(s.lumaBandwidthMHz), s.delayLine,
            firstFrame ? 0 : s.phosphorDecay, s.crtGamma, s.saturation, s.brightness,
            s.scanlines, s.beamMin, s.beamMax, s.hSpot,
            Float(s.maskType.rawValue), s.maskStrength, s.maskScale, glare ? s.bloom : 0,
            s.curvature, s.corner, s.vignette, s.noise,
            s.jitter, s.hum, Float(CACurrentMediaTime() - startTime), alpha,
            rect.x, rect.y, rect.z, rect.w,
            s.bloomRadius, Float(W), Float(H), glare ? 1 : 0,
            Float(hScale), Float(cropY), hRadius, mask,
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
        let times = gpuTimes
        cb.addCompletedHandler { b in times.add(b.gpuEndTime - b.gpuStartTime); sem.signal() }

        let now = CACurrentMediaTime()
        let dtex = drawable.texture
        // Nominal refresh rate: measured draw intervals are far too noisy for FrameBlend's threshold.
        if let hz = view.window?.screen?.maximumFramesPerSecond, hz > 0 { displayHz = Double(hz) }

        // Upload the newest frame (if any).
        var isNew = false
        if let f = mailbox.latest() {
            if f.seq != lastSeq {
                isNew = true; lastSeq = f.seq
                if f.format != format { setFormat(f.format) }
                signalPhase = f.phase
                idxCursor = (idxCursor + 1) % 3
                idxTex[idxCursor].replace(region: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0, withBytes: f.data, bytesPerRow: W * format.bytesPerPixel)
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

        let rect = displayRect(dtex.width, dtex.height)
        let useCRT = crtAvailable && settings.preset != .raw
        let pal = palette()
        if !useCRT {
            havePhos = false; havePrev = false
            encodeRaw(cb, target: dtex, rect: rect, pal: pal)
        } else {
            encodeCRT(cb, target: dtex, rect: rect, pal: pal, isNew: isNew, now: now)
        }
        encodeSkin(cb, target: dtex)
        maybeSnapshot(cb, rect: rect, pal: pal, useCRT: useCRT, isNew: isNew, now: now, size: (dtex.width, dtex.height))
        cb.present(drawable)
        cb.commit()

        fpsCount += 1
        if now - fpsStart >= 1 { displayFPS = Double(fpsCount) / (now - fpsStart); fpsCount = 0; fpsStart = now }
    }

    private func encodeRaw(_ cb: MTLCommandBuffer, target: MTLTexture, rect: SIMD4<Float>, pal: PaletteData) {
        guard let pipe = rawPipe else { return }
        let ru: [Float] = [rect.x, rect.y, rect.z, rect.w, Float(W), Float(H), Float(cropY), Float(pal.colours.count - 1)]
        let idx = idxTex[idxCursor]
        encode(cb, target: target, pipe: pipe, textures: [idx]) { enc in
            enc.setFragmentBytes(ru, length: ru.count * 4, index: 0)
            self.bind(pal, enc, index: 1)
        }
    }

    /// The per-emulated-frame pass: index texture (+ previous persisted frame) -> linear light.
    /// Machines with their own signal model get their pipeline and bindings here.
    private func encodeFramePass(_ cb: MTLCommandBuffer, target: MTLTexture, previous: MTLTexture,
                                 uniforms u: [Float], pal: PaletteData) {
        let pipe: MTLRenderPipelineState?
        switch format.kind {
        case .spectrum: pipe = framePipe
        case .nes: pipe = nesFramePipe
        }
        guard let pipe else { return }
        encode(cb, target: target, pipe: pipe, textures: [idxTex[idxCursor], previous]) { enc in
            enc.setFragmentBytes(u, length: u.count * 4, index: 0)
            self.bind(pal, enc, index: 1)
            if self.format.kind == .nes { self.bindComposite(enc) }
        }
    }

    /// Signal table and kernels of `nes_frame_fs`.
    private func bindComposite(_ enc: MTLRenderCommandEncoder) {
        let region = format.nesRegion
        let table = nesTables[region] ?? {
            let t = NESComposite.signalTable(region: region)
            let b = device.makeBuffer(bytes: t, length: t.count * 4, options: .storageModeShared)!
            nesTables[region] = b
            return b
        }()
        let key = [Float(region), settings.lumaBandwidthMHz, settings.chromaBandwidthMHz]
        if nesKernels?.key != key {
            nesKernels = (key, NESComposite.kernels(region: region, lumaMHz: settings.lumaBandwidthMHz,
                                                    chromaMHz: settings.chromaBandwidthMHz))
        }
        let p = NESComposite.parameters(kernels: nesKernels!.kernels, format: format, phase: signalPhase,
                                        dotCrawl: settings.dotCrawl)
        enc.setFragmentBuffer(table, offset: 0, index: 2)
        enc.setFragmentBytes(p, length: p.count * 4, index: 3)
    }

    /// Testing aid: one frame through the frame pass alone, without history. Returns the
    /// linear-light processed image (row by row) and the GPU time.
    func decodeFrame(_ bytes: UnsafeRawPointer, format f: FrameFormat,
                     phase: FrameSignalPhase = FrameSignalPhase()) -> (width: Int, pixels: [SIMD4<Float>], gpuSeconds: Double)? {
        if f != format { setFormat(f) }
        signalPhase = phase
        idxCursor = (idxCursor + 1) % 3
        idxTex[idxCursor].replace(region: MTLRegionMake2D(0, 0, W, H), mipmapLevel: 0, withBytes: bytes,
                                  bytesPerRow: W * f.bytesPerPixel)
        let target = tex(PW, H, .rgba16Float, cpu: false, rt: true)
        let stride = PW * 8
        guard let cb = queue.makeCommandBuffer(),
              let out = device.makeBuffer(length: stride * H, options: .storageModeShared) else { return nil }
        let u = makeUniforms(rect: SIMD4(0, 0, Float(PW), Float(H)), alpha: 1, firstFrame: true)
        encodeFramePass(cb, target: target, previous: phos[0], uniforms: u, pal: palette())
        cb.commit(); cb.waitUntilCompleted()
        let gpu = cb.gpuEndTime - cb.gpuStartTime
        guard let cb2 = queue.makeCommandBuffer(), let blit = cb2.makeBlitCommandEncoder() else { return nil }
        blit.copy(from: target, sourceSlice: 0, sourceLevel: 0, sourceOrigin: MTLOrigin(),
                  sourceSize: MTLSize(width: PW, height: H, depth: 1), to: out, destinationOffset: 0,
                  destinationBytesPerRow: stride, destinationBytesPerImage: stride * H)
        blit.endEncoding(); cb2.commit(); cb2.waitUntilCompleted()
        let half = out.contents().bindMemory(to: UInt16.self, capacity: PW * H * 4)
        // Half floats by hand: Float16 does not exist on Intel Macs.
        func float(_ h: UInt16) -> Float {
            let e = Int(h >> 10 & 31), m = Float(h & 1023)
            let v: Float = e == 0 ? m * 0x1p-24 : e == 31 ? (m == 0 ? .infinity : .nan) : (1 + m / 1024) * powf(2, Float(e - 15))
            return h & 0x8000 != 0 ? -v : v
        }
        let pixels = (0..<PW * H).map { i in
            SIMD4(float(half[i * 4]), float(half[i * 4 + 1]), float(half[i * 4 + 2]), float(half[i * 4 + 3]))
        }
        return (PW, pixels, gpu)
    }

    private func blendAlpha(now: Double) -> Float {
        guard frameBlending, havePrev else { return 1 }
        let dt = tsCur - tsPrev
        guard dt > 0.004, dt < 0.06 else { return 1 }
        let v = now - dt - 0.002          // present one frame behind so both frames exist
        return Float(min(max((v - tsPrev) / dt, 0), 1))
    }

    private func encodeCRT(_ cb: MTLCommandBuffer, target: MTLTexture, rect: SIMD4<Float>, pal: PaletteData,
                           isNew: Bool, now: Double) {
        guard framePipe != nil, let blendPipe, let blurPipe, let displayPipe = activeDisplayPipe else { return }
        var prevIdx = phosCur
        if isNew || !havePhos {
            let next = (phosCur + 1) % 3
            let first = !havePhos
            let u = makeUniforms(rect: rect, alpha: 1, firstFrame: first)
            encodeFramePass(cb, target: phos[next], previous: phos[phosCur], uniforms: u, pal: pal)
            prevIdx = phosCur
            phosCur = next
            havePrev = havePhos            // there is a previous persisted frame only if phos was valid
            havePhos = true
        } else {
            prevIdx = (phosCur + 2) % 3     // the frame before the current one
        }
        let curTex = phos[phosCur]
        let prevTex = havePrev ? phos[prevIdx] : curTex
        blending = FrameBlend.shouldBlend(displayHz: displayHz, contentHz: 1 / format.frameSeconds, wasBlending: blending)
        let alpha = havePrev && blending ? blendAlpha(now: now) : 1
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

    private func maybeSnapshot(_ cb: MTLCommandBuffer, rect: SIMD4<Float>, pal: PaletteData, useCRT: Bool,
                               isNew: Bool, now: Double, size: (Int, Int)) {
        guard let path = snapshotPath, !snapshotDone, now >= snapshotAt else { return }
        snapshotDone = true
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: displayFmt, width: size.0, height: size.1, mipmapped: false)
        d.usage = [.renderTarget, .shaderRead]
        d.storageMode = unified ? .shared : .managed
        guard let t = device.makeTexture(descriptor: d) else { return }
        if useCRT, let displayPipe = activeDisplayPipe {
            let u = makeUniforms(rect: rect, alpha: 1, firstFrame: false)
            var bloomTex: MTLTexture = blackTex
            if bloomOn { bloomTex = bloomB }
            encode(cb, target: t, pipe: displayPipe, textures: [blendTex, bloomTex]) { enc in
                enc.setFragmentBytes(u, length: u.count * 4, index: 0)
            }
        } else {
            encodeRaw(cb, target: t, rect: rect, pal: pal)
        }
        encodeSkin(cb, target: t)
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
