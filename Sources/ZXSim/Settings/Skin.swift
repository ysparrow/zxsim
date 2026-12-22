import Foundation
import simd

/// A television or monitor drawn around the picture: `Resources/Skins/<id>.png`, listed in
/// `skins.json`. Both are made by scripts/make-skins.swift. Preferences and profiles store the
/// id; one that this version does not know is kept there and shows no frame.
struct Skin: Decodable, Equatable, Identifiable, Sendable {
    let id: String
    let title: String
    /// Size of the image in pixels.
    let width: Float, height: Float
    /// The glass in the image: x, y, width, height. The image is transparent there.
    let opening: [Float]

    /// The bundled skins, in menu order.
    static let all: [Skin] = {
        guard let url = ResourceLocator.url("Skins/skins.json"), let d = try? Data(contentsOf: url) else { return [] }
        do {
            return try JSONDecoder().decode([Skin].self, from: d).filter { $0.opening.count == 4 && $0.opening[2] > 0 && $0.opening[3] > 0 }
        } catch { logErr("skins.json: \(error)"); return [] }
    }()

    static func find(_ id: String?) -> Skin? { id.flatMap { id in all.first { $0.id == id } } }

    var imageURL: URL? { ResourceLocator.url("Skins/\(id).png") }

    /// Size of the whole frame around a picture of `picture`, which just fits into the opening.
    func frameSize(picture: SIMD2<Float>) -> SIMD2<Float> {
        SIMD2(width, height) * max(picture.x / opening[2], picture.y / opening[3])
    }

    /// Where the frame and the glass are when the frame is centred in `size` (x, y, width, height).
    func layout(in size: SIMD2<Float>) -> (frame: SIMD4<Float>, glass: SIMD4<Float>) {
        let k = min(size.x / width, size.y / height)
        let x = (size.x - width * k) / 2, y = (size.y - height * k) / 2
        return (SIMD4(x, y, width * k, height * k),
                SIMD4(x + opening[0] * k, y + opening[1] * k, opening[2] * k, opening[3] * k))
    }
}
