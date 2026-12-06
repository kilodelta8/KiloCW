// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import SwiftUI

/// Focused Native Workspace:
///   - Top: Slim Audio Bar + Priority Routing + Live Speaker Monitor + Log Collapse Toggle
///   - Main Left: Metal Waterfall (200-1,200 Hz) + Docked Vertical Level Strip + Unified Chat-Room Stream
///     (with smooth inline bottom SAIT TX bar toggled via Ctrl+I / Cmd+I — no 4th side window!)
///   - Collapsible Right Pane (Window -> Toggle QSL Logger Cmd+L or top-bar icon):
///     Rapid QSL / ADIF 3.1.4 Logger with Date/Contest grouping & filtered ADIF export.
struct ContentView: View {
    @ObservedObject var vm: EngineViewModel
    @State private var keyMonitor: Any? = nil

    var body: some View {
        VStack(spacing: 0) {
            AudioBarView(vm: vm)

            if !vm.audioStatusMessage.isEmpty {
                HStack {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundColor(.orange)
                    Text(vm.audioStatusMessage)
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundColor(.orange)
                    Spacer()
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 4)
                .background(Color.orange.opacity(0.12))
            }

            HStack(spacing: 8) {
                // Main Waterfall + Chat-Room Stream (expands full-width when QSL Logger is hidden)
                VStack(spacing: 8) {
                    WaterfallPanelView(vm: vm)
                        .frame(minHeight: 165, idealHeight: 210, maxHeight: 260)

                    RxPaneView(vm: vm)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)

                // Collapsible QSL / ADIF 3.1.4 Logger Pane (Cmd+L or Hide/Show Log icon)
                if vm.isQsoLoggerVisible {
                    QsoLoggerView(vm: vm)
                        .frame(width: 295)
                        .transition(.move(edge: .trailing).combined(with: .opacity))
                }
            }
            .padding(8)
            .animation(.easeOut(duration: 0.16), value: vm.isQsoLoggerVisible)
        }
        .background(Color(red: 0.035, green: 0.045, blue: 0.068))
        .preferredColorScheme(.dark)
        .sheet(isPresented: $vm.showSettingsSheet) {
            SettingsView(vm: vm)
        }
        .onAppear {
            installKeyboardMonitor()
        }
        .onDisappear {
            if let monitor = keyMonitor {
                NSEvent.removeMonitor(monitor)
                keyMonitor = nil
            }
        }
    }

    private func installKeyboardMonitor() {
        guard keyMonitor == nil else { return }
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)

            // Cmd+, : Open Settings View
            if flags == .command && event.charactersIgnoringModifiers == "," {
                Task { @MainActor in
                    vm.showSettingsSheet = true
                }
                return nil
            }

            // Cmd+L : Toggle QSL Logger Pane
            if flags == .command && event.charactersIgnoringModifiers?.lowercased() == "l" {
                Task { @MainActor in
                    vm.toggleQsoLogger()
                }
                return nil
            }

            // Cmd+I or Ctrl+I : Toggle inline bottom TX bar inside chat-room window
            if (flags == .command || flags == .control),
               event.charactersIgnoringModifiers?.lowercased() == "i" {
                Task { @MainActor in
                    vm.toggleTxPane()
                }
                return nil
            }

            // Dual-Stage Esc (keyCode 53):
            //   1st Esc when bottom TX bar is open -> closes TX bar (active FIFO TX keeps sending)
            //   2nd Esc (or Esc when TX bar is closed & TX active) -> immediately halts TX + sends 0x18 abort
            if event.keyCode == 53 && !vm.showSettingsSheet {
                var handled = false
                MainActor.assumeIsolated {
                    handled = vm.handleEscapeKey()
                }
                if handled {
                    return nil
                }
            }

            // Left (123) / Right (124) arrows: Fine-tune waterfall +/- 5 Hz when not editing text
            if flags.isEmpty && (event.keyCode == 123 || event.keyCode == 124) && !vm.showSettingsSheet {
                let firstResp = NSApp.keyWindow?.firstResponder
                let isEditingText = (firstResp is NSTextView) || (firstResp is NSTextField)
                if !isEditingText {
                    let delta: Float = (event.keyCode == 123) ? -5.0 : 5.0
                    Task { @MainActor in
                        vm.nudgeLockFrequency(delta)
                    }
                    return nil
                }
            }

            return event
        }
    }
}
