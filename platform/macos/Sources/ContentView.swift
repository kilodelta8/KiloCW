//---------------------------------------------
// @file: platform/macos/Sources/ContentView.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Root workspace view wiring the audio bar, Metal waterfall, RX/TX chat stream, QSL logger, and global key monitor.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief Main macOS workspace container wiring all primary panes and global keyboard shortcuts.
///        - Top: Audio bar, priority routing, speaker monitor, and log toggle.
///        - Main Left: Metal waterfall (200-1,200 Hz), vertical level meter, and RX/TX chat stream
///          with docked inline TX bar (Ctrl+I / Cmd+I).
///        - Collapsible Right (Cmd+L): QSL / ADIF 3.1.4 logger.
struct ContentView: View {
    // MARK: - Observed State & Event Monitor Handle

    /// @brief Shared ViewModel driving subviews and keyboard commands.
    @ObservedObject var vm: EngineViewModel
    /// @brief Token returned by `NSEvent.addLocalMonitorForEvents`, removed in `onDisappear`.
    @State private var keyMonitor: Any? = nil

    // MARK: - View Body

    /// @brief Main workspace layout, diagnostic error banner, and Settings sheet.
    var body: some View {
        VStack(spacing: 0) {
            AudioBarView(vm: vm)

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

            HStack(spacing: 8) {
                VStack(spacing: 8) {
                    WaterfallPanelView(vm: vm)
                        .frame(minHeight: 165, idealHeight: 210, maxHeight: 260)

                    RxPaneView(vm: vm)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity)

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
        // Start CoreAudio after WindowGroup mounts so the UI is visible before any mic permission prompt.
        .task {
            await vm.performDeferredStartupAudioAutoStart()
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

    // MARK: - Global Keyboard Shortcut Flow

    /// @brief Installs a local AppKit `.keyDown` monitor for workspace shortcuts independent of SwiftUI focus:
    ///        `Cmd+,` (Settings), `Cmd+L` (QSL Logger), `Cmd+I`/`Ctrl+I` (TX bar),
    ///        dual-stage `Esc` (unfocus -> abort active TX with `0x18`), and Left/Right arrows (+/- 5 Hz).
    private func installKeyboardMonitor() {
        // SwiftUI can fire onAppear more than once; register only once.
        guard keyMonitor == nil else { return }
        keyMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            // Mask out device-dependent flags (Caps Lock, Fn) before comparing modifiers.
            let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)

            if flags == .command && event.charactersIgnoringModifiers == "," {
                Task { @MainActor in
                    vm.showSettingsSheet = true
                }
                return nil
            }

            if flags == .command && event.charactersIgnoringModifiers?.lowercased() == "l" {
                Task { @MainActor in
                    vm.toggleQsoLogger()
                }
                return nil
            }

            if (flags == .command || flags == .control),
               event.charactersIgnoringModifiers?.lowercased() == "i" {
                Task { @MainActor in
                    vm.focusTxCompose()
                }
                return nil
            }

            // Esc (53): 1st press releases text focus while active FIFO TX finishes;
            // 2nd press (or Esc while not editing) aborts active TX and sends 0x18.
            if event.keyCode == 53 && !vm.showSettingsSheet {
                var handled = false
                MainActor.assumeIsolated {
                    handled = vm.handleEscapeKey()
                }
                if handled {
                    return nil
                }
            }

            // Left (123) / Right (124): nudge lock pitch +/- 5 Hz when no text field is focused.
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
