#if os(macOS)
import Foundation
import SwiftUI
import MiraAskpassKit

private struct GlyphPoint {
    let x: Int
    let y: Int
}

private struct Particle {
    var x: Double
    var y: Double
    var ox: Double
    var oy: Double
    var color: UInt16
    var fromColor: UInt16
    var targetColor: UInt16
    var phase: UInt32
    var flags: Bool
}

private let sinQ15Table: [Int32] = [
    0, 3212, 6393, 9512, 12540, 15447, 18205, 20788, 23170,
    25330, 27245, 28898, 30274, 31357, 32138, 32610, 32767,
]

private func sinQ15(_ phase: UInt32) -> Int32 {
    let quad = (phase >> 14) & 3
    var p = phase & 0x3FFF
    if (quad & 1) != 0 {
        p = 0x4000 - p
    }
    let idx = Int(p >> 10)
    let frac = Int32(p & 0x3FF)
    if idx >= 16 {
        return (quad & 2) != 0 ? -32767 : 32767
    }
    let a = sinQ15Table[idx]
    let b = sinQ15Table[idx + 1]
    let v = a + (((b - a) * frac) >> 10)
    return (quad & 2) != 0 ? -v : v
}

private func cosQ15(_ phase: UInt32) -> Int32 {
    return sinQ15(phase &+ 16384)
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

private func clampPosition(_ value: Double) -> Double {
    return min(max(value, 4.0), 236.0)
}

private func smoothstepQ16(elapsedMs: UInt64, durationMs: UInt64) -> Int32 {
    if durationMs == 0 || elapsedMs >= durationMs {
        return 65536
    }
    let x = (elapsedMs << 16) / durationMs
    let q = (x * x * (3 * 65536 - 2 * x)) >> 32
    return Int32(q)
}

private func blend565(_ a: UInt16, _ b: UInt16, ease: Int32) -> UInt16 {
    if ease >= 65536 {
        return b
    }
    let t = Int(ease)
    let ar = Int((a >> 11) & 0x1F)
    let ag = Int((a >> 5) & 0x3F)
    let ab = Int(a & 0x1F)
    let br = Int((b >> 11) & 0x1F)
    let bg = Int((b >> 5) & 0x3F)
    let bb = Int(b & 0x1F)
    let r = max(0, min(31, ar + (((br - ar) * t) >> 16)))
    let g = max(0, min(63, ag + (((bg - ag) * t) >> 16)))
    let bl = max(0, min(31, ab + (((bb - ab) * t) >> 16)))
    return UInt16((r << 11) | (g << 5) | bl)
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
            let gx = bit % 32
            let gy = bit / 32
            points.append(
                GlyphPoint(
                    x: 120 + ((gx * 5 + 2) - 80),
                    y: 120 + ((gy * 5 + 2) - 80)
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

/// Stateful mirror of `mira_ui_core_t`: particle snapshot/reordering, smoothstep
/// transition timing from generated `transitionMs`, and firmware motion math.
private final class ParticleSimulator {
    private(set) var particles: [Particle] = []
    private var order: [Int] = []
    private var slots: [GlyphPoint] = []
    private var state: MiraParticleState?
    private var transitionStartMs: UInt64 = 0
    private var transitionEndMs: UInt64 = 0
    private var transitionDurationMs: UInt64 = 0

    init() {
        particles = (0..<512).map { Self.initialParticle(index: $0) }
    }

    private static func initialParticle(index: Int) -> Particle {
        let i = UInt32(index)
        let seed: UInt32 = 0x4d495241
        let h = hash32(seed ^ (i &* 2654435761 &+ 0x9e3779b9))
        let ang = h & 0xFFFF
        let rad = 24 + Int((h >> 16) % 64)
        let x = clampPosition(120.0 + Double(rad) * Double(cosQ15(ang)) / 32768.0)
        let y = clampPosition(120.0 + Double(rad) * Double(sinQ15(ang)) / 32768.0)
        return Particle(
            x: x,
            y: y,
            ox: x,
            oy: y,
            color: 0x07FF,
            fromColor: 0x07FF,
            targetColor: 0x07FF,
            phase: (h >> 8) & 0xFFFF,
            flags: (index & 1) != 0
        )
    }

    private static func halfPlane(_ dx: Double, _ dy: Double) -> Int {
        return (dy > 0 || (dy == 0 && dx >= 0)) ? 0 : 1
    }

    private func sortByAngle() -> [Int] {
        let n = particles.count
        var sorted = Array(0..<n)
        if n < 2 { return sorted }
        for i in 1..<n {
            let key = sorted[i]
            let kdx = particles[key].x - 120.0
            let kdy = particles[key].y - 120.0
            let kh = Self.halfPlane(kdx, kdy)
            var j = i
            while j > 0 {
                let prev = sorted[j - 1]
                let pdx = particles[prev].x - 120.0
                let pdy = particles[prev].y - 120.0
                let ph = Self.halfPlane(pdx, pdy)
                if ph < kh { break }
                if ph == kh {
                    let cross = pdx * kdy - pdy * kdx
                    if cross <= 0 { break }
                }
                sorted[j] = prev
                j -= 1
            }
            sorted[j] = key
        }
        return sorted
    }

    private func apply(state newState: MiraParticleState, nowMs: UInt64) {
        // Match firmware `mira_ui_core_apply_state`: 0 or >512 means 512.
        let requested = newState.particleCount
        let count = (requested == 0 || requested > 512) ? 512 : requested
        if particles.count < count {
            for index in particles.count..<count {
                particles.append(Self.initialParticle(index: index))
            }
        } else if particles.count > count {
            particles.removeLast(particles.count - count)
        }
        state = newState
        slots = glyphSlots(newState.glyph)
        let palette = newState.palette.isEmpty ? [UInt16(0x07FF)] : newState.palette
        for index in 0..<count {
            var p = particles[index]
            p.ox = p.x
            p.oy = p.y
            p.fromColor = p.color
            p.targetColor = palette[index % palette.count]
            p.phase = (p.phase & 0xFF) | ((UInt32(index) &* 977) << 8)
            particles[index] = p
        }
        transitionDurationMs = UInt64(max(newState.transitionMs, 0))
        transitionStartMs = nowMs
        transitionEndMs = nowMs + transitionDurationMs
        order = sortByAngle()
    }

    private func motionTarget(
        index: Int,
        count: Int,
        timeMs now: UInt32,
        phase: UInt32,
        flags: Bool,
        motion: MiraMotion
    ) -> (Double, Double) {
        let cx = 120
        let cy = 120
        let i = UInt32(index)
        var x: Int
        var y: Int

        switch motion {
        case .glyph:
            if !slots.isEmpty {
                let ordered = order.count == count ? order[index % count] : index
                let slot = slots[ordered % slots.count]
                let b = Int(sinQ15(phase &+ now &* 2) >> 16)
                let by = Int(sinQ15((phase &* 3) &+ now &* 2) >> 16)
                x = slot.x + b
                y = slot.y + by
            } else {
                let a = (phase &* 256) &+ (now &* 18) &+ (i &* 257)
                let rad = 34 + (index % 5) * 9
                x = cx + ((rad * Int(cosQ15(a))) >> 15)
                y = cy + ((rad * Int(sinQ15(a))) >> 15)
            }
        case .pulse:
            let period: UInt32 = 1800
            let t = (now &+ (i % 9) &* 90) % period
            let rad = 12 + (Int(t) * 110) / Int(period) + (index % 3) * 3
            let a = (phase &* 256) &+ i &* 3271
            x = cx + ((rad * Int(cosQ15(a))) >> 15)
            y = cy + ((rad * Int(sinQ15(a))) >> 15)
        case .ring:
            let denom = UInt32(max(count, 1))
            let a = (i &* 65536 / denom) &+ now &* 6
            let rad = 74 + Int(sinQ15((now &* 2) &+ i &* 512) >> 14)
            x = cx + ((rad * Int(cosQ15(a))) >> 15)
            y = cy + ((rad * Int(sinQ15(a))) >> 15)
        case .beacon:
            let period: UInt32 = 1500
            let t = (now &+ i &* 131) % period
            let rad = 8 + (Int(t) * 105) / Int(period)
            let denom = UInt32(max(count, 1))
            let a = (i &* 65536 / denom) &+ t &* 3
            x = cx + ((rad * Int(cosQ15(a))) >> 15)
            y = cy + ((rad * Int(sinQ15(a))) >> 15)
        case .swarm:
            let base = (phase & 0xFF) &* 256
            let sign = flags ? 1 : -1
            let orbit = 26 + sign * ((index % 7) * 6)
            let rad = orbit + Int(sinQ15((base &* 3) &+ now &* 2) >> 16)
            let a = base &+ now &* UInt32(flags ? 9 : 7)
            x = cx + ((rad * Int(cosQ15(a))) >> 15)
            y = cy + ((rad * Int(sinQ15(a))) >> 15)
        }

        x = (x - cx) * 3 / 4 + cx
        y = (y - cy) * 3 / 4 + cy
        if x < 4 { x = 4 } else if x > 236 { x = 236 }
        if y < 4 { y = 4 } else if y > 236 { y = 236 }
        return (Double(x), Double(y))
    }

    private func step(nowMs: UInt64) {
        guard let current = state, !particles.isEmpty else { return }
        let now32 = UInt32(truncatingIfNeeded: nowMs)
        var ease: Int32 = 65536
        if transitionEndMs > transitionStartMs && nowMs < transitionEndMs {
            let elapsed = nowMs > transitionStartMs ? nowMs - transitionStartMs : 0
            ease = smoothstepQ16(elapsedMs: elapsed, durationMs: transitionDurationMs)
        }
        let easeFactor = Double(ease) / 65536.0
        let count = particles.count
        for index in 0..<count {
            let p = particles[index]
            let target = motionTarget(
                index: index,
                count: count,
                timeMs: now32,
                phase: p.phase,
                flags: p.flags,
                motion: current.motion
            )
            particles[index].x = clampPosition(p.ox + (target.0 - p.ox) * easeFactor)
            particles[index].y = clampPosition(p.oy + (target.1 - p.oy) * easeFactor)
            particles[index].color = blend565(p.fromColor, p.targetColor, ease: ease)
        }
    }

    func advance(state newState: MiraParticleState, nowMs: UInt64) {
        if state?.name != newState.name || state?.id != newState.id {
            apply(state: newState, nowMs: nowMs)
        }
        step(nowMs: nowMs)
    }
}

/// Minimal 240x240 circular particle surface driven by generated firmware
/// state descriptors. There are no settings or secret-entry controls.
struct ParticleView: View {
    let state: MiraParticleState
    @State private var simulator = ParticleSimulator()

    var body: some View {
        TimelineView(.animation(minimumInterval: 1.0 / 30.0)) { timeline in
            let seconds = timeline.date.timeIntervalSinceReferenceDate
            let nowMs = UInt64(max(0.0, seconds * 1000.0))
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

    private func draw(context: inout GraphicsContext, size: CGSize, nowMs: UInt64) {
        simulator.advance(state: state, nowMs: nowMs)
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

        for particle in simulator.particles {
            let dot = CGRect(
                x: particle.x - 1.3,
                y: particle.y - 1.3,
                width: 2.6,
                height: 2.6
            )
            let color = Self.color(particle.color).opacity(0.92)
            context.fill(Path(ellipseIn: dot), with: .color(color))
        }
    }
}
#endif
