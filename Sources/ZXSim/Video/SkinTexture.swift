import ImageIO
import Metal

/// Loads a skin's image for the renderer.
enum SkinTexture {
    /// Mipmapped sRGB texture whose colours are premultiplied in linear light, which is where
    /// the frame is blended over the picture.
    static func load(_ url: URL, device: MTLDevice, queue: MTLCommandQueue) -> MTLTexture? {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
              let image = CGImageSourceCreateImageAtIndex(source, 0, nil),
              image.bitsPerComponent == 8, image.bitsPerPixel == 32, image.alphaInfo == .last,
              let data = image.dataProvider?.data as Data? else { return nil }
        let w = image.width, h = image.height, stride = image.bytesPerRow
        guard data.count >= stride * h else { return nil }
        var bytes = [UInt8](data)
        let linear = (0..<256).map { i -> Float in
            let c = Float(i) / 255
            return c <= 0.04045 ? c / 12.92 : powf((c + 0.055) / 1.055, 2.4)
        }
        bytes.withUnsafeMutableBufferPointer { p in
            for y in 0..<h {
                for o in Swift.stride(from: y * stride, to: y * stride + w * 4, by: 4) where p[o + 3] != 255 {
                    let a = Float(p[o + 3]) / 255
                    for k in o..<o + 3 {
                        let c = linear[Int(p[k])] * a
                        p[k] = UInt8(((c <= 0.0031308 ? c * 12.92 : 1.055 * powf(c, 1 / 2.4) - 0.055) * 255).rounded())
                    }
                }
            }
        }
        let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba8Unorm_srgb, width: w, height: h, mipmapped: true)
        d.usage = .shaderRead
        d.storageMode = device.hasUnifiedMemory ? .shared : .managed
        guard let t = device.makeTexture(descriptor: d) else { return nil }
        t.replace(region: MTLRegionMake2D(0, 0, w, h), mipmapLevel: 0, withBytes: bytes, bytesPerRow: stride)
        guard let cb = queue.makeCommandBuffer(), let blit = cb.makeBlitCommandEncoder() else { return nil }
        blit.generateMipmaps(for: t)
        blit.endEncoding(); cb.commit()
        return t
    }
}
