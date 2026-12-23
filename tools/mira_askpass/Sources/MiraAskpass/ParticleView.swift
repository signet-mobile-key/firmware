#if os(macOS)
import Foundation
import SwiftUI
import MiraAskpassKit

private struct GlyphPoint {
    let x: Double
    let y: Double
}

private func hash32(_ input: UInt32) -> UInt32 {
    var x = input
    x ^= x >> 16
    x = x &* 0x7feb352d
    x ^= x >> 15
    x = x &* 0x846ca68b
    x ^= x >> 16
    return x
}

private func sinQ15(_ phase: UInt32) -> Double {
    let unit = Double(phase & 0xFFFF) / 65536.0 * 2.0 * Double.pi
    return sin(unit)
}

private func cosQ15(_ phase: UInt32) -> Double {
    return sinQ15(phase &+ 16384)
}

/// Mirrors `mira_glyph_sample` in the firmware portable UI core.
private func glyphSlots(_ glyph: [UInt8], maxPoints: Int = 140) -> [GlyphPoint] {
    guard glyph.count >= 128, maxPoints > 0 else { return [] }
    var setBits = 0
    for bit in 0..<1024 {
        let byte = glyph[bit >> 3]
        if (byte & UInt8(1 << (bit & 7))) != 0 {
            setBits += 1
        }
    }
    guard setBits > 0 else { return [] }
    let wanted = min(setBits, maxPoints)
    var points: [GlyphPoint] = []
    points.reserveCapacity(wanted)
    var rank = 0
    var outIndex = 0
    var target = ((2 * outIndex + 1) * setBits) / (2 * wanted)
    for bit in 0..<1024 {
        if outIndex >= wanted { break }
        let byte = glyph[bit >> 3]
        if (byte & UInt8(1 << (bit & 7))) == 0 { continue }
        if rank == target {
            let gx = Double(bit % 32)
            let gy = Double(bit / 32)
            points.append(
                GlyphPoint(
                    x: 120.0 + ((gx * 5.0 + 2.0) - 80.0),
                    y: 120.0 + ((gy * 5.0 + 2.0) - 80.0)
                )
            )
            outIndex += 1
            if outIndex < wanted {
                target = ((2 * outIndex + 1) * setBits) / (2 * wanted)
            }
        }
        rank += 1
    }
    return points
}

private func particlePosition(
    index: Int,
    count: Int,
    timeMs: UInt32,
    state: MiraParticleState,
    slots: [GlyphPoint]
) -> (Double, Double) {
    let i = UInt32(index)
    let seed: UInt32 = 0x4d495241
    let h = hash32(seed ^ (i &* 2654435761 &+ 0x9e3779b9))
    let phase = (h >> 8) & 0xFFFF
    let flagged = (index & 1) != 0
    let cx = 120.0
    let cy = 120.0
    var x: Double
    var y: Double

    switch state.motion {
    case .glyph:
        if !slots.isEmpty {
            let slot = slots[index % slots.count]
            let jitterX = sinQ15(phase &+ timeMs &* 2) * 0.5
            let jitterY = sinQ15(phase &* 3 &+ timeMs &* 2) * 0.5
            x = slot.x + jitterX
            y = slot.y + jitterY
        } else {
            let angle = phase &* 256 &+ timeMs &* 18 &+ i &* 257
            let radius = 34.0 + Double(i % 5) * 9.0
            x = cx + radius * cosQ15(angle)
            y = cy + radius * sinQ15(angle)
        }
    case .pulse:
        let period: UInt32 = 1800
        let t = (timeMs &+ (i % 9) &* 90) % period
        let radius = 12.0 + Double(t) * 110.0 / Double(period) + Double((i % 3) * 3)
        let angle = phase &* 256 &+ i &* 3271
        x = cx + radius * cosQ15(angle)
        y = cy + radius * sinQ15(angle)
    case .ring:
        let denom = Double(max(count, 1))
        let angle = UInt32(Double(i) * 65536.0 / denom) &+ timeMs &* 6
        let radius = 74.0 + sinQ15(timeMs &* 2 &+ i &* 512) * 2.0
        x = cx + radius * cosQ15(angle)
        y = cy + radius * sinQ15(angle)
    case .beacon:
        let period: UInt32 = 1500
        let t = (timeMs &+ i &* 131) % period
        let radius = 8.0 + Double(t) * 105.0 / Double(period)
        let denom = Double(max(count, 1))
        let angle = UInt32(Double(i) * 65536.0 / denom) &+ t &* 3
        x = cx + radius * cosQ15(angle)
        y = cy + radius * sinQ15(angle)
    case .swarm:
        let base = (phase & 0xFF) &* 256
        let sign = flagged ? 1.0 : -1.0
        let orbit = 26.0 + sign * Double((i % 7) * 6)
        let radius = orbit + sinQ15(base &* 3 &+ timeMs &* 2) * 0.5
        let angle = base &+ timeMs &* (flagged ? 9 : 7)
        x = cx + radius * cosQ15(angle)
        y = cy + radius * sinQ15(angle)
    }

    x = (x - cx) * 0.75 + cx
    y = (y - cy) * 0.75 + cy
    return (min(max(x, 4.0), 236.0), min(max(y, 4.0), 236.0))
}

/// Minimal 240x240 circular particle surface driven by generated firmware
/// state descriptors. There are no settings or secret-entry controls.
struct ParticleView: View {
    let state: MiraParticleState
    private let slots: [GlyphPoint]

    init(state: MiraParticleState) {
        self.state = state
        self.slots = glyphSlots(state.glyph)
    }

    var body: some View {
        TimelineView(.animation(minimumInterval: 1.0 / 30.0)) { timeline in
            let seconds = timeline.date.timeIntervalSinceReferenceDate
            let nowMs = UInt32(truncatingIfNeeded: Int64(seconds * 1000.0))
            Canvas { context, size in
                draw(context: &context, size: size, nowMs: nowMs)
            }
        }
        .frame(width: 240, height: 240)
        .clipShape(Circle())
        .overlay(Circle().strokeBorder(Color.white.opacity(0.12), lineWidth: 1))
        .accessibilityLabel(Text(state.name))
    }

    private static func color(_ rgb565: UInt16) -> Color {
        let r = Double((rgb565 >> 11) & 0x1F) / 31.0
        let g = Double((rgb565 >> 5) & 0x3F) / 63.0
        let b = Double(rgb565 & 0x1F) / 31.0
        return Color(red: r, green: g, blue: b)
    }

    private func draw(context: inout GraphicsContext, size: CGSize, nowMs: UInt32) {
        let fullRect = CGRect(origin: .zero, size: size)
        let background = Self.color(state.background)
        context.fill(Path(fullRect), with: .color(background))
        context.fill(
            Path(fullRect),
            with: .radialGradient(
                Gradient(colors: [Color.clear, Color.black.opacity(0.35)]),
                center: CGPoint(x: size.width / 2.0, y: size.height / 2.0),
                startRadius: 95.0,
                endRadius: 145.0
            )
        )

        let palette = state.palette.isEmpty ? [UInt16(0x07FF)] : state.palette
        let colors = palette.map(Self.color)
        let count = min(max(state.particleCount, 0), 512)
        for index in 0..<count {
            let (x, y) = particlePosition(
                index: index,
                count: count,
                timeMs: nowMs,
                state: state,
                slots: slots
            )
            let dot = CGRect(x: x - 1.3, y: y - 1.3, width: 2.6, height: 2.6)
            let color = colors[index % colors.count].opacity(0.92)
            context.fill(Path(ellipseIn: dot), with: .color(color))
        }
    }
}
#endif
