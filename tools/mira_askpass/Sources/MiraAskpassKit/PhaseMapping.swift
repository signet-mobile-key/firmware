import Foundation

/// Bridge lifecycle phases shown by the minimal askpass particle surface.
public enum AskpassPhase: String, CaseIterable, Sendable {
    case agentWaitKey = "AGENT_WAIT_KEY"
    case agentWaitTouch = "AGENT_WAIT_TOUCH"
    case agentSigned = "AGENT_SIGNED"
    case agentError = "AGENT_ERROR"
    case online = "ONLINE"
    case idle = "IDLE"

    public var stateName: String { rawValue }

    /// Interaction phases keep the minimal panel visible until the bridge
    /// reports a terminal phase or the user presses Cancel.
    public var isInteraction: Bool {
        switch self {
        case .agentWaitKey, .agentWaitTouch:
            return true
        case .agentSigned, .agentError, .online, .idle:
            return false
        }
    }

    public var isTerminal: Bool { !isInteraction }

    /// Terminal phases are shown briefly before the window is hidden; the
    /// helper process stays alive for reuse on the next interaction.
    public var terminalDisplaySeconds: Double {
        switch self {
        case .agentWaitKey, .agentWaitTouch:
            return 0.0
        case .agentSigned:
            return 1.0
        case .agentError:
            return 0.9
        case .online, .idle:
            return 0.6
        }
    }

    public var statusText: String {
        switch self {
        case .agentWaitKey:
            return "Waiting for MIRA and YubiKey"
        case .agentWaitTouch:
            return "Touch your YubiKey"
        case .agentSigned:
            return "Signed"
        case .agentError:
            return "Request failed"
        case .online:
            return "Online"
        case .idle:
            return "Idle"
        }
    }
}

/// Local agent lifecycle events emitted by the Rust bridge.
public enum AgentEvent: Sendable {
    case listRequest
    case signRequest
    case signed
    case failure
    case timeout
    case idle
    case online
}

/// Pure lifecycle -> phase mapping shared by the helper and host tests.
public func mapAgentEvent(_ event: AgentEvent) -> AskpassPhase {
    switch event {
    case .listRequest:
        return .agentWaitKey
    case .signRequest:
        return .agentWaitTouch
    case .signed:
        return .agentSigned
    case .failure, .timeout:
        return .agentError
    case .idle:
        return .idle
    case .online:
        return .online
    }
}

/// Input protocol lines written by the Rust bridge to the helper's stdin.
public enum AskpassInputLine: Equatable, Sendable {
    case state(String)
    case status(String)
    case quit
    case cancel
    case unknown
}

public func parseAskpassInputLine(_ line: String) -> AskpassInputLine {
    let trimmed = line.trimmingCharacters(in: .whitespacesAndNewlines)
    if trimmed.isEmpty {
        return .unknown
    }
    if trimmed == "QUIT" {
        return .quit
    }
    if trimmed == "CANCEL" {
        return .cancel
    }
    if trimmed.hasPrefix("STATE ") {
        let name = String(trimmed.dropFirst("STATE ".count))
        if !name.isEmpty && name.count <= 64 {
            return .state(name)
        }
        return .unknown
    }
    if trimmed.hasPrefix("STATUS ") {
        let text = String(trimmed.dropFirst("STATUS ".count))
        if text.isEmpty {
            return .unknown
        }
        // Keep the single status line short; never echo arbitrary multiline data.
        return .status(String(text.prefix(120)))
    }
    return .unknown
}
