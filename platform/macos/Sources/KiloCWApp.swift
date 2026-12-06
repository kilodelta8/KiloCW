//---------------------------------------------
// @file: platform/macos/Sources/KiloCWApp.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: macOS application entry point, AppKit lifecycle delegate, main SwiftUI WindowGroup, and global menu-bar keyboard shortcuts.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief AppKit application delegate enforcing dark appearance, foreground activation, and single-window termination.
final class KiloCWAppDelegate: NSObject, NSApplicationDelegate {
    /// @brief Configures activation policy, forces Dark Aqua appearance, and brings the main window to front on launch.
    /// @param notification System launch notification delivered by AppKit.
    func applicationDidFinishLaunching(_ notification: Notification) {
        // Ensure app appears in Dock/Cmd+Tab even when launched directly as a standalone binary.
        NSApp.setActivationPolicy(.regular)
        NSApp.appearance = NSAppearance(named: .darkAqua)
        NSApp.activate(ignoringOtherApps: true)
    }

    /// @brief Terminates the process cleanly when the operator closes the main KiloCW window.
    /// @param sender The running NSApplication instance.
    /// @return `true` so closing the last window exits the app and wipes ephemeral RAM chat buffers.
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

/// @brief Top-level SwiftUI application entry point hosting the KiloCW desktop window and menu bar commands.
@main
struct KiloCWApp: App {
    // MARK: - Application State & Delegate

    /// @brief Bridges AppKit lifecycle callbacks into the SwiftUI `App` lifecycle.
    @NSApplicationDelegateAdaptor(KiloCWAppDelegate.self) var appDelegate
    /// @brief Shared reactive ViewModel owning the `libkilocw_core` C++ engine, CoreAudio, and IOKit serial monitor.
    @StateObject private var vm = EngineViewModel()

    // MARK: - Scene Hierarchy & Menu Commands

    /// @brief Primary macOS window scene and menu-bar command hierarchy (Settings, Window, and CW operations).
    var body: some Scene {
        // Primary single-window CW transceiver workspace (default 1280x720, min 1080x600).
        WindowGroup("KiloCW") {
            ContentView(vm: vm)
                .frame(minWidth: 1080, minHeight: 600)
        }
        .defaultSize(width: 1280, height: 720)
        .windowStyle(.titleBar)
        .commands {
            // Suppress File -> New Window since KiloCW operates as a single-instance transceiver workspace.
            CommandGroup(replacing: .newItem) {}

            // Replace standard Preferences menu item with KiloCW Settings sheet trigger (Cmd+,).
            CommandGroup(replacing: .appSettings) {
                Button("Settings…") {
                    vm.showSettingsSheet = true
                }
                .keyboardShortcut(",", modifiers: [.command])
            }

            // Window menu addition: collapsible right-hand QSL/ADIF logger toggle (Cmd+L).
            CommandGroup(after: .windowSize) {
                Divider()
                Button(vm.isQsoLoggerVisible ? "Hide QSL Logger" : "Show QSL Logger") {
                    vm.toggleQsoLogger()
                }
                .keyboardShortcut("l", modifiers: [.command])
            }

            // Dedicated "CW" top-level menu exposing TX, tuning, diagnostics, and export shortcuts.
            CommandMenu("CW") {
                // TX pane visibility and emergency abort (Cmd+I / Cmd+.).
                Button("Toggle TX Compose") {
                    vm.toggleTxPane()
                }
                .keyboardShortcut("i", modifiers: [.command])

                Button("Abort Active Transmission") {
                    vm.abortTx()
                }
                .keyboardShortcut(".", modifiers: [.command])

                Divider()

                // Waterfall frequency snap and +/- 5 Hz fine tuning (Cmd+Shift+S, Opt+Left/Right).
                Button("Snap to Sidetone Pitch") {
                    vm.snapToSidetonePreset()
                }
                .keyboardShortcut("s", modifiers: [.command, .shift])

                Button("Tune Down 5 Hz") {
                    vm.nudgeLockFrequency(-5.0)
                }
                .keyboardShortcut(.leftArrow, modifiers: [.option])

                Button("Tune Up 5 Hz") {
                    vm.nudgeLockFrequency(5.0)
                }
                .keyboardShortcut(.rightArrow, modifiers: [.option])

                Divider()

                // Offline verification toggles: synthetic CW generator & simulated KiloCW hardware keyer.
                Button("Toggle Test Signal") {
                    vm.toggleTestSignal()
                }
                .keyboardShortcut("t", modifiers: [.command, .shift])

                Button("Toggle Simulated KiloCW Keyer") {
                    vm.toggleSimulatedKiloCwKeyer()
                }
                .keyboardShortcut("k", modifiers: [.command, .shift])

                Divider()

                // Session PDF transcript export (Cmd+Shift+P) and full ADIF 3.1.4 logbook export (Cmd+E).
                Button("Export Session Transcript (PDF)…") {
                    vm.exportChatPdf()
                }
                .keyboardShortcut("p", modifiers: [.command, .shift])

                Button("Export ADIF 3.1.4…") {
                    vm.exportAdifPanel()
                }
                .keyboardShortcut("e", modifiers: [.command])
            }

            // Help menu additions: one-click diagnostic error reporting to GitHub Issues or maintainer email.
            CommandGroup(replacing: .help) {
                Button("Report Issue on GitHub…") {
                    vm.openErrorReportOnGitHub()
                }
                Button("Email Error Report (kilo.kilo.delta8@gmail.com)…") {
                    vm.openErrorReportByEmail()
                }
            }
        }
    }
}
