// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import SwiftUI

/// 3-Pane Focused Workspace:
///   1. Top/Left: Slim Audio Bar + Interactive Metal Waterfall + RX Decoded Text Stream
///   2. Adjacent Split (Cmd+I / Ctrl+I): TX Compose & FIFO Queue Pane
///   3. Dedicated 3rd Pane: Rapid QSO ADIF 3.1.4 Logger
struct ContentView: View {
    @ObservedObject var vm: EngineViewModel
    @State private var keyMonitor: Any? = nil

    var body: some View {
        VStack(spacing: 0) {
            // Slim Audio & Control Bar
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

            // Main 3-Pane Focused Workspace
            HStack(spacing: 8) {
                // Pane 1 (+ optional Pane 2 adjacent split): Waterfall on top, RX (+ TX split) below
                VStack(spacing: 8) {
                    WaterfallPanelView(vm: vm)
                        .frame(minHeight: 165, idealHeight: 205, maxHeight: 250)

                    HStack(spacing: 8) {
                        RxPaneView(vm: vm)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)

                        if vm.isTxPaneOpen {
                            TxComposeView(vm: vm)
                                .frame(minWidth: 300, idealWidth: 350, maxWidth: 430, maxHeight: .infinity)
                                .transition(.move(edge: .trailing).combined(with: .opacity))
                        }
                    }
                    .animation(.easeOut(duration: 0.14), value: vm.isTxPaneOpen)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)

                // Dedicated 3rd Pane: Rapid QSO ADIF Logger
                QsoLoggerView(vm: vm)
                    .frame(width: 285)
            }
            .padding(8)
        }
        .background(Color(red: 0.035, green: 0.045, blue: 0.068))
        .preferredColorScheme(.dark)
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

            // Cmd+I or Ctrl+I: Toggle TX Compose split pane
            if (flags == .command || flags == .control),
               event.charactersIgnoringModifiers?.lowercased() == "i" {
                Task { @MainActor in
                    vm.toggleTxPane()
                }
                return nil
            }

            // Esc (keyCode 53): Abort active TX if sending, or close TX pane
            if event.keyCode == 53 {
                var handled = false
                MainActor.assumeIsolated {
                    handled = vm.handleEscapeKey()
                }
                if handled {
                    return nil
                }
            }

            // Left (123) / Right (124) arrows: Fine-tune waterfall +/- 5 Hz when not editing a text field
            if flags.isEmpty && (event.keyCode == 123 || event.keyCode == 124) {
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
