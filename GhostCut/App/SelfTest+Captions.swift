import AppKit
import AVFoundation
import CoreImage

/// Captions' look: the settings on the caption track.
extension SelfTest {
    /// An image on a clear frame of this size: RGBA bytes, the top row first.
    static func pixels(_ image: CIImage?, _ size: CGSize) -> [UInt8] {
        let w = Int(size.width), h = Int(size.height)
        var data = [UInt8](repeating: 0, count: w * h * 4)
        guard let image, let cg = TimelineCompositor.context.createCGImage(image, from: CGRect(origin: .zero, size: size)) else { return data }
        data.withUnsafeMutableBytes { buf in
            if let ctx = CGContext(data: buf.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                   space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) {
                ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
            }
        }
        return data
    }

    /// Where the pixels at least this opaque are: left, right, top and bottom (rows from the top).
    static func inked(_ data: [UInt8], _ size: CGSize, alpha: UInt8 = 200) -> (x0: Int, x1: Int, y0: Int, y1: Int)? {
        let w = Int(size.width), h = Int(size.height)
        var x0 = w, x1 = -1, y0 = h, y1 = -1
        for y in 0..<h {
            for x in 0..<w where data[(y * w + x) * 4 + 3] >= alpha {
                x0 = min(x0, x); x1 = max(x1, x); y0 = min(y0, y); y1 = max(y1, y)
            }
        }
        return x1 < 0 ? nil : (x0, x1, y0, y1)
    }

    // Check the actual pixels. A second boundingRect call can still report two lines
    // even when AppKit draws the last words on a clipped third line.
    static func multilineTitleTracking() -> Bool {
        let examples: [(String, String, Double)] = [
            ("At Melba Gully, you", "can see blue glow worms", 32),
            ("Yarra Bend Park is just", "twenty minutes from the city", 30),
            ("It's about A$140 to", "170, wetsuit and gear included", 30),
        ]
        var ok = true
        for (first, last, size) in examples {
            for (scale, tracking): (CGFloat, Double) in [(1, 1), (2, 1), (2, 10)] {
                let frame = CGSize(width: 1920 * scale, height: 1080 * scale)
                let style = TextStyle(string: first + "\n" + last, size: size, tracking: tracking)
                guard let image = TextRenderer.image(style, renderSize: frame) else { return false }
                let box = image.extent
                let bottom = image.transformed(by: CGAffineTransform(translationX: -box.minX, y: -box.minY))
                let half = CGSize(width: box.width, height: floor(box.height / 2))
                let ink = inked(pixels(bottom, half), half)
                let pt = CGFloat(size) * scale
                let expected = (last as NSString).size(withAttributes: [
                    .font: TextRenderer.font(style, size: pt), .tracking: pt * CGFloat(tracking / 100)
                ]).width
                let width = ink.map { CGFloat($0.x1 - $0.x0 + 1) } ?? 0
                if abs(width - expected) > pt * 0.5 {
                    log("TITLE MULTILINE FAIL \(last) at \(pt)pt: ink \(width), expected \(expected)")
                    ok = false
                }
            }
        }
        return ok
    }

    private static func said(_ words: [(String, Double)], end: Double) -> CaptionBlock {
        var out: [CaptionBlock.Word] = []
        for (i, w) in words.enumerated() {
            out.append(CaptionBlock.Word(start: w.1, end: i + 1 < words.count ? words[i + 1].1 - 0.05 : end - 0.3, text: w.0,
                                         source: w.1, covers: [w.1]))
        }
        return CaptionBlock(clipID: UUID(), assetID: UUID(), start: words[0].1, end: end, words: out)
    }

    /// The caption track's own look: font, spacing, shadow, place and words appearing as they're said.
    static func captionStyle() -> Bool {
        let size = CGSize(width: 1280, height: 720)
        // Nothing new set: it still draws, and the file is as it was.
        let plain = CaptionStyle()
        let same = inked(pixels(CaptionLayer(start: 0, end: 0, words: ["so", "here's"], lit: 1, style: plain).image(output: size), size), size) != nil
        let old = try? JSONDecoder().decode(CaptionStyle.self, from: Data(#"{"size":64,"y":0.78,"highlight":true}"#.utf8))
        let keys = ((try? JSONSerialization.jsonObject(with: JSONEncoder().encode(plain))) as? [String: Any]).map { Set($0.keys) }
        var set = plain
        set.fontName = "Helvetica"; set.tracking = 4; set.shadow = TextShadow(); set.align = .left; set.x = 0.2
        set.reveal = true
        let kept = (try? JSONDecoder().decode(CaptionStyle.self, from: JSONEncoder().encode(set))) == set
        let files = old == plain && keys == ["size", "y", "highlight", "textColor", "highlightColor", "outline", "outlineColor"]
            && kept

        // Words appearing as they're said: one layer a word, each to the next word, none past the caption.
        var reveal = plain
        reveal.reveal = true
        reveal.highlight = false
        reveal.shadow = TextShadow()
        let two = said([("hello", 1), ("world", 1.5)], end: 3)
        let steps = CaptionRenderer.layers([two], style: reveal)
        let timed = steps.count == 2 && steps[0].shown == 1 && steps[0].lit == nil && steps[0].start == 1 && steps[0].end == 1.5
            && steps[1].shown == nil && steps[1].start == 1.5 && steps[1].end == 3
        var both = reveal
        both.highlight = true
        let lit = CaptionRenderer.layers([two], style: both).map(\.lit) == [0, 1]
        // A caption cut short by the next: no word's layer outlasts it.
        let short = said([("one", 1), ("two", 1.5), ("three", 2.5)], end: 2)
        let cut = CaptionRenderer.layers([short], style: plain)
        let clamped = cut.count == 2 && cut.allSatisfy { $0.end <= 2 && $0.start < $0.end }
        // The word to come leaves nothing behind (no outline, no shadow), and the one showing doesn't move.
        var unmoved = false, clear = false
        if steps.count == 2 {
            let first = pixels(steps[0].image(output: size), size), second = pixels(steps[1].image(output: size), size)
            let w = Int(size.width), h = Int(size.height)
            // Where the second word is: opaque with both showing, not with one.
            var from = w
            for y in 0..<h {
                for x in 0..<w where second[(y * w + x) * 4 + 3] >= 200 && first[(y * w + x) * 4 + 3] < 200 { from = min(from, x) }
            }
            if from < w, let all = inked(second, size), let one = inked(first, size), one.x1 < from {
                clear = true
                unmoved = one.x0 == all.x0
                for y in 0..<h {
                    for x in 0..<w {
                        let i = (y * w + x) * 4
                        if x >= from + 24, first[i + 3] != 0 { clear = false }
                        if x < from - 24, first[i..<i + 4] != second[i..<i + 4] { unmoved = false }
                    }
                }
            }
        }

        // Left, right: that edge of the words sits at the place across, and stays inside the frame.
        var edge = plain
        edge.outline = false
        edge.highlight = false
        edge.align = .left
        edge.x = 0.25
        let leftBox = inked(pixels(CaptionRenderer.layers([said([("left", 1), ("edge", 2)], end: 3)], style: edge).first?.image(output: size), size), size)
        edge.align = .right
        edge.x = 0.75
        let rightBox = inked(pixels(CaptionRenderer.layers([said([("right", 1), ("edge", 2)], end: 3)], style: edge).first?.image(output: size), size), size)
        edge.x = 0.99
        edge.align = .left
        let insideBox = inked(pixels(CaptionRenderer.layers([said([("kept", 1), ("inside", 2)], end: 3)], style: edge).first?.image(output: size), size), size)
        // With no place set, they rest at the margin on their side rather than starting from the middle.
        edge.x = nil
        let restBox = inked(pixels(CaptionRenderer.layers([said([("rests", 1), ("here", 2)], end: 3)], style: edge).first?.image(output: size), size), size)
        let aligned = abs((leftBox?.x0 ?? -99) - 320) <= 8 && abs((rightBox?.x1 ?? -99) - 960) <= 8
            && (insideBox?.x1 ?? 9999) < 1280 && (insideBox?.x0 ?? 0) > 900
            && abs((restBox?.x0 ?? -99) - 90) <= 8

        // A font that isn't there falls back to the system's; one that is draws in it.
        var fonted = plain
        fonted.fontName = "No Such Font 4821"
        let missing = CaptionRenderer.layers([two], style: fonted).first
        fonted.fontName = "Helvetica"
        let found = CaptionRenderer.layers([two], style: fonted).first
        let fallback = missing?.font == nil && inked(pixels(missing?.image(output: size), size), size) != nil
            && found?.font != nil && pixels(found?.image(output: size), size) != pixels(missing?.image(output: size), size)

        let good = same && files && timed && lit && clamped && clear && unmoved && aligned && fallback
        log("CAPTION STYLE \(good ? "OK" : "FAIL") same=\(same) files=\(files) timed=\(timed) lit=\(lit) clamped=\(clamped) clear=\(clear) unmoved=\(unmoved) aligned=\(aligned) \(leftBox.map { "\($0.x0)" } ?? "-")/\(rightBox.map { "\($0.x1)" } ?? "-") fallback=\(fallback)")
        return good
    }

}
