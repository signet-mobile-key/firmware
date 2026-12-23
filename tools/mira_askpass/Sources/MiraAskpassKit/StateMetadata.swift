import Foundation

/// Motion families mirrored from firmware `mira_motion_t`.
public enum MiraMotion: String, CaseIterable, Sendable {
    case swarm
    case glyph
    case pulse
    case ring
    case beacon
}

/// One generated firmware particle state descriptor.
///
/// `GeneratedStates.swift` is produced by `tools/gen_glyphs.py` from
/// `components/mira_ui/state_defs.c` and the 32x32 glyph masks.
public struct MiraParticleState: Equatable, Sendable {
    public let id: UInt32
    public let name: String
    public let glyphName: String?
    public let glyph: [UInt8]
    public let palette: [UInt16]
    public let background: UInt16
    public let motion: MiraMotion
    public let transitionMs: Int
    public let particleCount: Int

    public init(
        id: UInt32,
        name: String,
        glyphName: String?,
        glyph: [UInt8],
        palette: [UInt16],
        background: UInt16,
        motion: MiraMotion,
        transitionMs: Int,
        particleCount: Int
    ) {
        self.id = id
        self.name = name
        self.glyphName = glyphName
        self.glyph = glyph
        self.palette = palette
        self.background = background
        self.motion = motion
        self.transitionMs = transitionMs
        self.particleCount = particleCount
    }
}
