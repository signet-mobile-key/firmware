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

final class AppDelegate: NSObject, NSApplicationDelegate {
    private let model = AskpassModel()
    private var window: NSWindow?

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
        win.contentView = hosting
        win.center()
        win.level = .floating
        window = win
        showWindow()
        NSApp.activate(ignoringOtherApps: true)
        startStdinReader()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }

    private func showWindow() {
        window?.orderFrontRegardless()
    }

    func handle(line: String) {
        switch parseAskpassInputLine(line) {
        case .state(let name):
            if let phase = AskpassPhase(rawValue: name) {
                model.apply(phase: phase)
                showWindow()
            }
        case .status(let text):
            model.apply(status: text)
            showWindow()
        case .quit:
            NSApp.terminate(nil)
        case .cancel, .unknown:
            break
        }
    }

    private func cancel() {
        if let data = "CANCEL\n".data(using: .utf8) {
            try? FileHandle.standardOutput.write(contentsOf: data)
        }
        NSApp.terminate(nil)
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
