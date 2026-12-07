//---------------------------------------------
// @file: platform/macos/Sources/ContentView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Root SwiftUI workspace container assembling the top audio bar, Metal waterfall, unified RX/TX chat stream, collapsible QSL logger, and global AppKit key-down monitor.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief Focused native macOS workspace container coordinating all primary panes and global keyboard shortcuts.
///        - Top: Slim Audio Bar + Priority Routing + Live Speaker Monitor + Log Collapse Toggle.
///        - Main Left: Metal Waterfall (200-1,200 Hz) + Docked Vertical Level Strip + Unified Chat-Room Stream
///          (with smooth inline bottom SAIT TX bar toggled via Ctrl+I / Cmd+I — no 4th side window).
///        - Collapsible Right Pane (Window -> Toggle QSL Logger Cmd+L or top-bar icon):
///          Rapid QSL / ADIF 3.1.4 Logger with Date/Contest grouping & filtered ADIF export.
struct ContentView: View {
    // MARK: - Observed State & Event Monitor Handle

    /// @brief Shared reactive ViewModel driving all subviews and keyboard commands.
    @ObservedObject var vm: EngineViewModel
    /// @brief Opaque token returned by `NSEvent.addLocalMonitorForEvents` for cleanup in `onDisappear`.
    @State private var keyMonitor: Any? = nil

    // MARK: - View Body

    /// @brief Composes the full-window dark-mode workspace, conditional audio error banner, and Settings modal sheet.
    var body: some View {
        VStack(spacing: 0) {
            // Top bar: audio routing, speaker monitor, level meter, test tone, pitch snap, keyer popover, and pane toggles.
            AudioBarView(vm: vm)

            // Conditional diagnostic error strip with one-click GitHub Issues & Email reporting.
            if vm.hasActiveErrorReport || !vm.audioStatusMessage.isEmpty {
                HStack(spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundColor(.orange)
                    Text(vm.hasActiveErrorReport
                         ? "[\(vm.activeErrorComponent)] \(vm.activeErrorSummary)"
                         : vm.audioStatusMessage)
                        .font(.system(size: 11, design: .monospaced))
                        .foregroundColor(.orange)
                        .lineLimit(2)

                    Spacer(minLength: 6)

                    Button(action: { vm.openErrorReportOnGitHub() }) {
                        HStack(spacing: 4) {
                            Image(systemName: "ladybug.fill")
                                .font(.system(size: 9.5))
                            Text("Report on GitHub")
                                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                        }
                        .foregroundColor(.black)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 3)
                        .background(Color(red: 1.0, green: 0.72, blue: 0.14))
                        .cornerRadius(4)
                    }
                    .buttonStyle(.plain)
                    .help("Open a pre-filled bug report on github.com/kilodelta8/KiloCW/issues")

                    Button(action: { vm.openErrorReportByEmail() }) {
                        HStack(spacing: 4) {
                            Image(systemName: "envelope.fill")
                                .font(.system(size: 9.5))
                            Text("Email Report")
                                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                        }
                        .foregroundColor(.white)
                        .padding(.horizontal, 7)
                        .padding(.vertical, 3)
                        .background(Color.white.opacity(0.14))
                        .cornerRadius(4)
                    }
                    .buttonStyle(.plain)
                    .help("Send diagnostic report to kilo.kilo.delta8@gmail.com")

                    Button(action: { vm.copyErrorReportToClipboard() }) {
                        Image(systemName: "doc.on.doc")
                            .font(.system(size: 10))
                            .foregroundColor(Color(white: 0.75))
                            .padding(4)
                    }
                    .buttonStyle(.plain)
                    .help("Copy diagnostic report to clipboard")

                    Button(action: { vm.dismissErrorReport() }) {
                        Image(systemName: "xmark")
                            .font(.system(size: 10, weight: .bold))
                            .foregroundColor(Color(white: 0.65))
                            .padding(4)
                    }
                    .buttonStyle(.plain)
                    .help("Dismiss error banner")
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 5)
                .background(Color.orange.opacity(0.13))
            }

            // Main horizontal split: Left Waterfall + Chat Stream (flexible), Right Collapsible QSL Logger (fixed 295 pt).
            HStack(spacing: 8) {
                // Main Waterfall + Chat-Room Stream (expands full-width when QSL Logger is hidden).
                VStack(spacing: 8) {
                    WaterfallPanelView(vm: vm)
                        .frame(minHeight: 165, idealHeight: 210, maxHeight: 260)

                    RxPaneView(vm: vm)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)

                // Collapsible QSL / ADIF 3.1.4 Logger Pane (Cmd+L or Hide/Show Log icon).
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
        // Modal Settings sheet (Cmd+, or gear icon).
        .sheet(isPresented: $vm.showSettingsSheet) {
            SettingsView(vm: vm)
        }
        // Defer priority CoreAudio input auto-start until after the SwiftUI WindowGroup mounts.
        .task {
            await vm.performDeferredStartupAudioAutoStart()
        }
        // Install local AppKit key-down interceptor on mount and release it on tear-down.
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

    // MARK: - Global Keyboard Shortcut Flow

    /// @brief Installs a local AppKit `.keyDown` event monitor to intercept workspace shortcuts regardless of SwiftUI focus.
    ///        Handles `Cmd+,` (Settings), `Cmd+L` (QSL Logger), `Cmd+I`/`Ctrl+I` (Inline TX bar),
    ///        dual-stage `Esc` (hide TX bar -> abort active TX with `0x18`), and bare Left/Right arrows (+/- 5 Hz tuning).
    private func installKeyboardMonitor() {
        // Guard against duplicate registration across SwiftUI view re-appearances.
        guard keyMonitor == nil else { return }
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            // Strip device-dependent bits (e.g., Caps Lock/Function) for clean modifier matching.
            let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)

            // Cmd+, : Open Settings View (swallow event by returning nil).
            if flags == .command && event.charactersIgnoringModifiers == "," {
                Task { @MainActor in
                    vm.showSettingsSheet = true
                }
                return nil
            }

            // Cmd+L : Toggle QSL Logger Pane.
            if flags == .command && event.charactersIgnoringModifiers?.lowercased() == "l" {
                Task { @MainActor in
                    vm.toggleQsoLogger()
                }
                return nil
            }

            // Cmd+I or Ctrl+I : Focus the permanent inline bottom TX bar inside chat-room window.
            if (flags == .command || flags == .control),
               event.charactersIgnoringModifiers?.lowercased() == "i" {
                Task { @MainActor in
                    vm.focusTxCompose()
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

            // Left (123) / Right (124) arrows: Fine-tune waterfall +/- 5 Hz only when no text field holds focus.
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

            // Pass unhandled key events through to standard AppKit/SwiftUI responder chain.
            return event
        }
    }
}
