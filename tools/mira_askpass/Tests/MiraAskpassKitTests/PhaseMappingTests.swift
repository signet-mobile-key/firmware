import XCTest
@testable import MiraAskpassKit

final class PhaseMappingTests: XCTestCase {
    func testAgentEventsMapToFirmwarePhaseNames() {
        XCTAssertEqual(mapAgentEvent(.listRequest), .agentWaitKey)
        XCTAssertEqual(mapAgentEvent(.signRequest), .agentWaitTouch)
        XCTAssertEqual(mapAgentEvent(.signed), .agentSigned)
        XCTAssertEqual(mapAgentEvent(.failure), .agentError)
        XCTAssertEqual(mapAgentEvent(.timeout), .agentError)
        XCTAssertEqual(mapAgentEvent(.idle), .idle)
        XCTAssertEqual(mapAgentEvent(.online), .online)

        XCTAssertEqual(AskpassPhase.agentWaitKey.stateName, "AGENT_WAIT_KEY")
        XCTAssertEqual(AskpassPhase.agentWaitTouch.stateName, "AGENT_WAIT_TOUCH")
        XCTAssertEqual(AskpassPhase.agentSigned.stateName, "AGENT_SIGNED")
        XCTAssertEqual(AskpassPhase.agentError.stateName, "AGENT_ERROR")
        XCTAssertEqual(AskpassPhase.online.stateName, "ONLINE")
        XCTAssertEqual(AskpassPhase.idle.stateName, "IDLE")
    }

    func testInteractionAndTerminalWindowPolicy() {
        XCTAssertTrue(AskpassPhase.agentWaitKey.isInteraction)
        XCTAssertTrue(AskpassPhase.agentWaitTouch.isInteraction)
        XCTAssertEqual(AskpassPhase.agentWaitKey.terminalDisplaySeconds, 0.0)
        XCTAssertEqual(AskpassPhase.agentWaitTouch.terminalDisplaySeconds, 0.0)

        for phase in [AskpassPhase.agentSigned, .agentError, .online, .idle] {
            XCTAssertTrue(phase.isTerminal)
            XCTAssertFalse(phase.isInteraction)
            XCTAssertGreaterThan(phase.terminalDisplaySeconds, 0.0)
            XCTAssertLessThanOrEqual(phase.terminalDisplaySeconds, 1.5)
        }
    }

    func testPhaseStatusLinesAreShortAndSecretFree() {
        let forbidden = ["pin", "password", "secret", "tskey", "private key"]
        for phase in AskpassPhase.allCases {
            let status = phase.statusText.lowercased()
            XCTAssertLessThanOrEqual(phase.statusText.count, 40)
            for word in forbidden {
                XCTAssertFalse(status.contains(word), "unexpected marker \(word)")
            }
        }
    }

    func testGeneratedMetadataCoversEveryBridgePhase() {
        for phase in AskpassPhase.allCases {
            let state = MiraGeneratedStates.state(named: phase.stateName)
            XCTAssertNotNil(state, "missing generated state \(phase.stateName)")
            guard let state else { continue }
            XCTAssertEqual(state.name, phase.stateName)
            XCTAssertEqual(state.palette.count, 3)
            XCTAssertLessThanOrEqual(state.glyph.count, 128)
            XCTAssertGreaterThan(state.transitionMs, 0)
            XCTAssertGreaterThan(state.particleCount, 0)
            if state.glyphName != nil {
                XCTAssertEqual(state.glyph.count, 128)
            }
        }
        XCTAssertGreaterThanOrEqual(MiraGeneratedStates.all.count, 16)
        XCTAssertNotNil(MiraGeneratedStates.state(named: "BOOT"))
        XCTAssertNotNil(MiraGeneratedStates.state(named: "IDLE"))
    }

    func testInputLineParserOnlyAcceptsShortStateAndStatusLines() {
        XCTAssertEqual(parseAskpassInputLine("STATE AGENT_WAIT_TOUCH\n"), .state("AGENT_WAIT_TOUCH"))
        XCTAssertEqual(parseAskpassInputLine("STATUS Touch your YubiKey\n"), .status("Touch your YubiKey"))
        XCTAssertEqual(parseAskpassInputLine("QUIT\n"), .quit)
        XCTAssertEqual(parseAskpassInputLine("CANCEL\n"), .cancel)
        XCTAssertEqual(parseAskpassInputLine(""), .unknown)
        XCTAssertEqual(parseAskpassInputLine("STATE \n"), .unknown)
        XCTAssertEqual(parseAskpassInputLine("STATUS \n"), .unknown)
        XCTAssertEqual(parseAskpassInputLine("OTHER something"), .unknown)

        let longLine = "STATUS " + String(repeating: "x", count: 200)
        guard case .status(let text) = parseAskpassInputLine(longLine) else {
            return XCTFail("expected status line")
        }
        XCTAssertEqual(text.count, 120)
    }
}
