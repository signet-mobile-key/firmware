#if os(macOS)
import AppKit
import Combine
import SwiftUI
import MiraAskpassKit

final class AskpassModel: ObservableObject {
    @Published private(set) var phase: AskpassPhase = .agentWaitKey
    @Published private(set) var status: String = AskpassPhase.agentWaitKey.statusText

    var state: MiraParticleState {
        if let generated = MiraGeneratedStates.state(named: phase.stateName) {
            return generated
        }
        return MiraGeneratedStates.all.first ?? MiraParticleState(
            id: 0x100,
            name: "IDLE",
            glyphName: nil,
            glyph: [],
            palette: [0x07FF, 0xA81F, 0x041F],
            background: 0x0000,
            motion: .swarm,
            transitionMs: 1000,
            particleCount: 512
        )
    }

    func apply(phase newPhase: AskpassPhase) {
        phase = newPhase
        status = newPhase.statusText
    }

    func apply(status newStatus: String) {
        status = newStatus
    }
}

struct AskpassRootView: View {
    @ObservedObject var model: AskpassModel
    let onCancel: () -> Void

    var body: some View {
        VStack(spacing: 10) {
            ParticleView(state: model.state)
            Text(model.status)
                .font(.system(size: 13, weight: .medium))
                .foregroundColor(.white)
                .lineLimit(2)
                .multilineTextAlignment(.center)
                .frame(minHeight: 34)
            Button("Cancel", action: onCancel)
                .buttonStyle(.bordered)
                .keyboardShortcut(.cancelAction)
        }
        .padding(16)
        .frame(width: 272)
        .background(Color(red: 0.04, green: 0.05, blue: 0.07))
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private let model = AskpassModel()
    private var window: NSWindow?
    private var hideWorkItem: DispatchWorkItem?

    func applicationDidFinishLaunching(_ notification: Notification) {
        let root = AskpassRootView(model: model, onCancel: { [weak self] in
            self?.cancel()
        })
        let hosting = NSHostingView(rootView: root)
        let win = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 272, height: 360),
            styleMask: [.titled, .closable],
            backing: .buffered,
            defer: false
        )
        win.title = "Signet One Agent"
        win.isReleasedWhenClosed = false
        win.isMovableByWindowBackground = true
        win.delegate = self
        win.contentView = hosting
        win.center()
        win.level = .floating
        window = win
        startStdinReader()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        cancel()
        return false
    }

    private func showWindow(activate: Bool) {
        window?.orderFrontRegardless()
        if activate {
            NSApp.activate(ignoringOtherApps: true)
        }
    }

    private func cancelHide() {
        hideWorkItem?.cancel()
        hideWorkItem = nil
    }

    private func scheduleHide(after seconds: Double) {
        cancelHide()
        let work = DispatchWorkItem { [weak self] in
            self?.hideWorkItem = nil
            self?.window?.orderOut(nil)
        }
        hideWorkItem = work
        DispatchQueue.main.asyncAfter(deadline: .now() + seconds, execute: work)
    }

    func handle(line: String) {
        switch parseAskpassInputLine(line) {
        case .state(let name):
            if let phase = AskpassPhase(rawValue: name) {
                model.apply(phase: phase)
                showWindow(activate: phase.isInteraction)
                if phase.isInteraction {
                    cancelHide()
                } else {
                    scheduleHide(after: phase.terminalDisplaySeconds)
                }
            }
        case .status(let text):
            model.apply(status: text)
            if model.phase.isInteraction {
                cancelHide()
                showWindow(activate: false)
            }
        case .quit:
            cancelHide()
            NSApp.terminate(nil)
        case .cancel, .unknown:
            break
        }
    }

    private func cancel() {
        cancelHide()
        // Only interaction phases can be cancelled; terminal phases (Signed /
        // Error / Online / Idle) are informational and must not emit a stale
        // CANCEL that could race with the next request.
        if model.phase.isInteraction {
            if let data = "CANCEL\n".data(using: .utf8) {
                try? FileHandle.standardOutput.write(contentsOf: data)
            }
        }
        window?.orderOut(nil)
    }

    private func startStdinReader() {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let input = FileHandle.standardInput
            var buffer = Data()
            while true {
                let chunk = input.availableData
                if chunk.isEmpty { break }
                buffer.append(chunk)
                while let newlineIndex = buffer.firstIndex(of: UInt8(ascii: "\n")) {
                    let lineData = buffer.subdata(in: buffer.startIndex..<newlineIndex)
                    buffer.removeSubrange(buffer.startIndex...newlineIndex)
                    let line = String(decoding: lineData, as: UTF8.self)
                    DispatchQueue.main.async {
                        self?.handle(line: line)
                    }
                }
            }
            DispatchQueue.main.async {
                NSApp.terminate(nil)
            }
        }
    }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.accessory)
app.run()
#else
import Foundation

// The UI uses AppKit/SwiftUI and requires macOS; Linux builds only exercise
// the shared MiraAskpassKit metadata and phase-mapping tests.
fatalError("MiraAskpass requires macOS (AppKit/SwiftUI).")
#endif
