import AppKit
import CoreGraphics
import Darwin
import Foundation

extension MediaEngine {
    private static var colorSpaceHashCache: [NSColorSpace: UInt64] = [:]

    private static func colorSpaceFingerprint(_ cs: NSColorSpace) -> UInt64 {
        if let cached = colorSpaceHashCache[cs] {
            return cached
        }
        var hash: UInt64 = 0xcbf29ce484222325
        let prime: UInt64 = 0x100000001b3

        @inline(__always)
        func mixByte(_ byte: UInt8) {
            hash ^= UInt64(byte)
            hash &*= prime
        }

        @inline(__always)
        func mixUInt64(_ value: UInt64) {
            var v = value.littleEndian
            for _ in 0..<8 {
                mixByte(UInt8(truncatingIfNeeded: v))
                v >>= 8
            }
        }

        mixUInt64(UInt64(bitPattern: Int64(cs.colorSpaceModel.rawValue)))
        mixUInt64(UInt64(bitPattern: Int64(cs.numberOfColorComponents)))
        if let cgName = cs.cgColorSpace?.name as String? {
            mixByte(1)
            let utf8 = cgName.utf8
            mixUInt64(UInt64(utf8.count))
            for byte in utf8 {
                mixByte(byte)
            }
        } else {
            mixByte(0)
        }
        if let icc = cs.iccProfileData {
            mixByte(1)
            mixUInt64(UInt64(icc.count))
            icc.withUnsafeBytes { raw in
                guard let base = raw.baseAddress?.assumingMemoryBound(to: UInt8.self) else { return }
                let rawPtr = UnsafeRawPointer(base)
                var offset = 0
                let alignedEnd = raw.count & ~7
                while offset < alignedEnd {
                    hash ^= rawPtr.loadUnaligned(fromByteOffset: offset, as: UInt64.self).littleEndian
                    hash &*= prime
                    offset &+= 8
                }
                while offset < raw.count {
                    hash ^= UInt64(base[offset])
                    hash &*= prime
                    offset &+= 1
                }
            }
        } else {
            mixByte(0)
        }

        if colorSpaceHashCache.count >= 64 {
            colorSpaceHashCache.removeAll(keepingCapacity: true)
        }
        colorSpaceHashCache[cs] = hash
        return hash
    }

    static func cursorFingerprint(_ cursor: NSCursor) -> UInt64? {
        var hash: UInt64 = 0xcbf29ce484222325
        let prime: UInt64 = 0x100000001b3

        @inline(__always)
        func mixByte(_ byte: UInt8) {
            hash ^= UInt64(byte)
            hash &*= prime
        }

        @inline(__always)
        func mixUInt64(_ value: UInt64) {
            var v = value.littleEndian
            for _ in 0..<8 {
                mixByte(UInt8(truncatingIfNeeded: v))
                v >>= 8
            }
        }

        @inline(__always)
        func mixBytes(_ ptr: UnsafePointer<UInt8>, count: Int) {
            let raw = UnsafeRawPointer(ptr)
            var offset = 0
            let alignedEnd = count & ~7
            while offset < alignedEnd {
                let word = raw.loadUnaligned(fromByteOffset: offset, as: UInt64.self).littleEndian
                hash ^= word
                hash &*= prime
                offset &+= 8
            }
            while offset < count {
                hash ^= UInt64(ptr[offset])
                hash &*= prime
                offset &+= 1
            }
        }

        @inline(__always)
        func mixPlane(_ ptr: UnsafePointer<UInt8>, rowBytes: Int, bytesPerRow: Int, height: Int) {
            guard rowBytes > 0 else { return }
            if rowBytes == bytesPerRow {
                mixBytes(ptr, count: rowBytes * height)
            } else {
                for row in 0..<height {
                    mixBytes(ptr.advanced(by: row * bytesPerRow), count: rowBytes)
                }
            }
        }

        let hotSpot = cursor.hotSpot
        mixUInt64((hotSpot.x + 0.0).bitPattern)
        mixUInt64((hotSpot.y + 0.0).bitPattern)
        let imageSize = cursor.image.size
        mixUInt64((imageSize.width + 0.0).bitPattern)
        mixUInt64((imageSize.height + 0.0).bitPattern)

        let reps = cursor.image.representations
        var allReadableBitmaps = !reps.isEmpty
        if allReadableBitmaps {
            for rep in reps {
                guard let bitmap = rep as? NSBitmapImageRep,
                      bitmap.pixelsWide > 0,
                      bitmap.pixelsHigh > 0,
                      bitmap.bitsPerPixel > 0,
                      bitmap.bitmapData != nil else {
                    allReadableBitmaps = false
                    break
                }
                if bitmap.isPlanar {
                    let planeCount = bitmap.numberOfPlanes
                    guard planeCount > 0, planeCount <= 5 else {
                        allReadableBitmaps = false
                        break
                    }
                    var planes = [UnsafeMutablePointer<UInt8>?](repeating: nil, count: 5)
                    planes.withUnsafeMutableBufferPointer { buf in
                        bitmap.getBitmapDataPlanes(buf.baseAddress!)
                    }
                    for i in 0..<planeCount where planes[i] == nil {
                        allReadableBitmaps = false
                        break
                    }
                    if !allReadableBitmaps { break }
                }
            }
        }

        if allReadableBitmaps {
            mixByte(1)
            mixUInt64(UInt64(reps.count))
            for rawRep in reps {
                guard let rep = rawRep as? NSBitmapImageRep, let data = rep.bitmapData else { continue }
                mixUInt64(UInt64(bitPattern: Int64(rep.pixelsWide)))
                mixUInt64(UInt64(bitPattern: Int64(rep.pixelsHigh)))
                mixUInt64(UInt64(bitPattern: Int64(rep.bitsPerPixel)))
                mixUInt64(UInt64(bitPattern: Int64(rep.bitsPerSample)))
                mixUInt64(UInt64(bitPattern: Int64(rep.samplesPerPixel)))
                mixUInt64(UInt64(rep.bitmapFormat.rawValue))
                mixByte(rep.isPlanar ? 1 : 0)
                mixUInt64(UInt64(bitPattern: Int64(rep.numberOfPlanes)))
                let colorSpaceUTF8 = rep.colorSpaceName.rawValue.utf8
                mixUInt64(UInt64(colorSpaceUTF8.count))
                for byte in colorSpaceUTF8 {
                    mixByte(byte)
                }
                mixUInt64(colorSpaceFingerprint(rep.colorSpace))

                if rep.isPlanar {
                    let planeCount = rep.numberOfPlanes
                    var planes = [UnsafeMutablePointer<UInt8>?](repeating: nil, count: 5)
                    planes.withUnsafeMutableBufferPointer { buf in
                        rep.getBitmapDataPlanes(buf.baseAddress!)
                    }
                    let bitsPerPlanePixel = rep.bitsPerSample > 0 ? rep.bitsPerSample : rep.bitsPerPixel
                    let rowBytes = min(rep.bytesPerRow, (rep.pixelsWide * bitsPerPlanePixel + 7) / 8)
                    for planeIndex in 0..<planeCount {
                        mixUInt64(UInt64(planeIndex))
                        if let planePtr = planes[planeIndex] {
                            mixPlane(planePtr, rowBytes: rowBytes, bytesPerRow: rep.bytesPerRow, height: rep.pixelsHigh)
                        }
                    }
                } else {
                    let rowBytes = min(rep.bytesPerRow, (rep.pixelsWide * rep.bitsPerPixel + 7) / 8)
                    mixPlane(data, rowBytes: rowBytes, bytesPerRow: rep.bytesPerRow, height: rep.pixelsHigh)
                }
            }
            return hash
        }

        guard let tiff = cursor.image.tiffRepresentation else { return nil }
        mixByte(2)
        tiff.withUnsafeBytes { raw in
            if let base = raw.baseAddress?.assumingMemoryBound(to: UInt8.self), raw.count > 0 {
                mixBytes(base, count: raw.count)
            }
        }
        return hash
    }

    private static let knownCursorShapes: [UInt64: String] = {
        let pairs: [(NSCursor, String)] = [
            (.arrow, "default"),
            (.iBeam, "text"),
            (.iBeamCursorForVerticalLayout, "text"),
            (.pointingHand, "pointer"),
            (.openHand, "grab"),
            (.closedHand, "grabbing"),
            (.resizeLeftRight, "ew-resize"),
            (.resizeLeft, "ew-resize"),
            (.resizeRight, "ew-resize"),
            (.resizeUpDown, "ns-resize"),
            (.resizeUp, "ns-resize"),
            (.resizeDown, "ns-resize"),
            (.crosshair, "crosshair"),
            (.operationNotAllowed, "not-allowed"),
        ]
        var table: [UInt64: String] = [:]
        table.reserveCapacity(pairs.count)
        for (cursor, name) in pairs {
            guard let fingerprint = cursorFingerprint(cursor) else { continue }
            if table[fingerprint] == nil {
                table[fingerprint] = name
            }
        }
        return table
    }()

    private typealias CursorSeedFunction = @convention(c) () -> Int32

    private static let currentCursorSeedFunction: CursorSeedFunction? = {
        let rtldDefault = UnsafeMutableRawPointer(bitPattern: -2)
        guard let symbol = dlsym(rtldDefault, "CGSCurrentCursorSeed")
            ?? dlsym(rtldDefault, "SLSCurrentCursorSeed") else {
            return nil
        }
        return unsafeBitCast(symbol, to: CursorSeedFunction.self)
    }()

    static func currentSystemCursorSeed() -> Int32? {
        guard let fn = currentCursorSeedFunction else { return nil }
        let seed = fn()
        return seed != 0 ? seed : nil
    }

    @MainActor
    struct CursorShapeCache {
        private struct SeedEntry {
            let seed: Int32
            let shape: String
        }

        private struct IdentityEntry {
            weak var cursor: NSCursor?
            weak var image: NSImage?
            let hotSpot: NSPoint
            let imageSize: NSSize
            let representationIDs: [ObjectIdentifier]
            let shape: String

            func matches(_ candidate: NSCursor) -> Bool {
                guard let cursor, cursor === candidate,
                      let image, image === candidate.image,
                      hotSpot == candidate.hotSpot,
                      imageSize == candidate.image.size else {
                    return false
                }
                let reps = candidate.image.representations
                guard reps.count == representationIDs.count else { return false }
                for index in reps.indices where ObjectIdentifier(reps[index]) != representationIDs[index] {
                    return false
                }
                return true
            }
        }

        private var seedEntry: SeedEntry?
        private var identityEntry: IdentityEntry?

        mutating func reset() {
            seedEntry = nil
            identityEntry = nil
        }

        mutating func currentShape(
            seedProvider: () -> Int32?,
            cursorProvider: () -> NSCursor?,
            shapeResolver: (NSCursor) -> String
        ) -> String {
            if let seed = seedProvider(), seed != 0 {
                if let entry = seedEntry, entry.seed == seed {
                    return entry.shape
                }
                guard let current = cursorProvider() else {
                    seedEntry = nil
                    identityEntry = nil
                    return "default"
                }
                let shape: String
                if let identity = identityEntry, identity.matches(current) {
                    shape = identity.shape
                } else {
                    shape = shapeResolver(current)
                    identityEntry = Self.makeIdentityEntry(for: current, shape: shape)
                }
                seedEntry = SeedEntry(seed: seed, shape: shape)
                return shape
            }

            seedEntry = nil
            guard let current = cursorProvider() else {
                identityEntry = nil
                return "default"
            }
            if let identity = identityEntry, identity.matches(current) {
                return identity.shape
            }
            let shape = shapeResolver(current)
            identityEntry = Self.makeIdentityEntry(for: current, shape: shape)
            return shape
        }

        private static func makeIdentityEntry(for cursor: NSCursor, shape: String) -> IdentityEntry {
            IdentityEntry(
                cursor: cursor,
                image: cursor.image,
                hotSpot: cursor.hotSpot,
                imageSize: cursor.image.size,
                representationIDs: cursor.image.representations.map(ObjectIdentifier.init),
                shape: shape
            )
        }
    }

    private static var systemCursorCache = CursorShapeCache()

    static func resetCursorShapeCache() {
        systemCursorCache.reset()
    }

    static func cursorShape(for cursor: NSCursor) -> String {
        guard let fingerprint = cursorFingerprint(cursor) else { return "default" }
        return knownCursorShapes[fingerprint] ?? "default"
    }

    static func currentCursorShape() -> String {
        systemCursorCache.currentShape(
            seedProvider: { currentSystemCursorSeed() },
            cursorProvider: { NSCursor.currentSystem },
            shapeResolver: { cursorShape(for: $0) }
        )
    }
}
