import Foundation
import CryptoKit

/// The document remains self-contained. Only retrackable motion is cached.
enum StabilizationCache {
    static func key(url: URL, start: Double, end: Double) -> String? {
        guard let attributes = try? FileManager.default.attributesOfItem(atPath: url.path),
              let modified = attributes[.modificationDate] as? Date,
              let size = attributes[.size] as? NSNumber else { return nil }
        let inode = (attributes[.systemFileNumber] as? NSNumber)?.uint64Value ?? 0
        let value = ["motion-v1", url.standardizedFileURL.path, size.stringValue, String(inode),
                     String(modified.timeIntervalSince1970.bitPattern),
                     String((start * 60000).rounded()), String((end * 60000).rounded())].joined(separator: "\n")
        return SHA256.hash(data: Data(value.utf8)).map { String(format: "%02x", $0) }.joined()
    }

    private static var folder: URL {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent(Bundle.main.bundleIdentifier ?? "GhostCut", isDirectory: true)
            .appendingPathComponent("Stabilization", isDirectory: true)
    }

    static func read(_ key: String) -> CameraMotion? {
        let url = folder.appendingPathComponent(key + ".motion")
        guard let data = try? NSData(contentsOf: url, options: .mappedIfSafe),
              let plain = try? data.decompressed(using: .lzfse),
              let motion = try? PropertyListDecoder().decode(CameraMotion.self, from: plain as Data),
              !motion.steps.isEmpty, motion.aspect > 0 else { return nil }
        try? FileManager.default.setAttributes([.modificationDate: Date()], ofItemAtPath: url.path)
        return motion
    }

    static func store(_ motion: CameraMotion, key: String) {
        let fm = FileManager.default
        let encoder = PropertyListEncoder()
        encoder.outputFormat = .binary
        do {
            try fm.createDirectory(at: folder, withIntermediateDirectories: true)
            let data = try (encoder.encode(motion) as NSData).compressed(using: .lzfse)
            try data.write(to: folder.appendingPathComponent(key + ".motion"), options: .atomic)
            let keys: Set<URLResourceKey> = [.contentModificationDateKey, .fileSizeKey, .isRegularFileKey]
            let urls = try fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: Array(keys))
            var entries: [(URL, Date, Int)] = []
            for url in urls where url.pathExtension == "motion" {
                guard let info = try? url.resourceValues(forKeys: keys), info.isRegularFile == true else { continue }
                entries.append((url, info.contentModificationDate ?? .distantPast, info.fileSize ?? 0))
            }
            var bytes = 0
            for (url, _, size) in entries.sorted(by: { $0.1 > $1.1 }) {
                bytes += size
                if bytes > 512 * 1024 * 1024 { try? fm.removeItem(at: url) }
            }
        } catch { /* Cache failures must never prevent a project edit. */ }
    }
}

extension Clip {
    func stabilizationRange(length: Double?) -> Range<Double>? {
        guard kind == .video, !isFreeze, sourceLength > 0 else { return nil }
        if playsBackwards {
            guard let length else { return nil }
            let high = length - sourceStart
            guard high > 0 else { return nil }
            return max(0, high - sourceLength)..<high
        }
        return sourceStart..<(sourceStart + sourceLength)
    }
}
