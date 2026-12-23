//---------------------------------------------
// @file: platform/macos/Sources/KiloCWApp.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: macOS app entry point, AppKit delegate, main WindowGroup, and menu-bar shortcuts.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AppKit
import SwiftUI

/// @brief AppKit delegate setting dark appearance, foreground activation, and quit-on-close.
final class KiloCWAppDelegate: NSObject, NSApplicationDelegate {
    /// @brief Sets activation policy, forces Dark Aqua, and activates the window on launch.
    /// @param notification Launch notification from AppKit.
    func applicationDidFinishLaunching(_ notification: Notification) {
        // Needed so the app shows up in the Dock and Cmd+Tab when launched directly as a bare binary.
        NSApp.setActivationPolicy(.regular)
        NSApp.appearance = NSAppearance(named: .darkAqua)
        NSApp.activate(ignoringOtherApps: true)
    }

    /// @brief Exits the process when the main window closes.
    /// @param sender Running NSApplication instance.
    /// @return `true` so closing the window terminates the app and drops RAM-only chat buffers.
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

/// @brief Top-level SwiftUI app hosting the main window and menu-bar commands.
@main
struct KiloCWApp: App {
    // MARK: - Application State & Delegate

    /// @brief AppKit lifecycle delegate adaptor.
    @NSApplicationDelegateAdaptor(KiloCWAppDelegate.self) var appDelegate
    /// @brief Shared ViewModel owning the libkilocw_core engine, CoreAudio, and IOKit serial monitor.
    @StateObject private var vm = EngineViewModel()

    // MARK: - Scene Hierarchy & Menu Commands

    /// @brief Main window scene and menu-bar commands.
    var body: some Scene {
        WindowGroup("KiloCW") {
            ContentView(vm: vm)
                .frame(minWidth: 1080, minHeight: 600)
        }
        .defaultSize(width: 1280, height: 720)
        .windowStyle(.titleBar)
        .commands {
            // Single-window app: hide File -> New Window.
            CommandGroup(replacing: .newItem) {}

            CommandGroup(replacing: .appSettings) {
                Button("Settings…") {
                    vm.showSettingsSheet = true
                }
                .keyboardShortcut(",", modifiers: [.command])
            }

            CommandGroup(after: .windowSize) {
                Divider()
                Button(vm.isQsoLoggerVisible ? "Hide QSL Logger" : "Show QSL Logger") {
                    vm.toggleQsoLogger()
                }
                .keyboardShortcut("l", modifiers: [.command])
            }

            CommandMenu("CW") {
                Button("Toggle TX Compose") {
                    vm.toggleTxPane()
                }
                .keyboardShortcut("i", modifiers: [.command])

                Button("Abort Active Transmission") {
                    vm.abortTx()
                }
                .keyboardShortcut(".", modifiers: [.command])

                Divider()

                Button("Snap to Nearest Signal") {
                    vm.snapToNearestSignal()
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

                Button("Toggle Test Signal") {
                    vm.toggleTestSignal()
                }
                .keyboardShortcut("t", modifiers: [.command, .shift])

                Button("Toggle Simulated KiloCW Keyer") {
                    vm.toggleSimulatedKiloCwKeyer()
                }
                .keyboardShortcut("k", modifiers: [.command, .shift])

                Divider()

                Button("Print QSO Log (All)…") {
                    vm.printQsoLog(contestId: nil)
                }
                .keyboardShortcut("p", modifiers: [.command])

                Button("Export Session Transcript (PDF)…") {
                    vm.exportChatPdf()
                }
                .keyboardShortcut("p", modifiers: [.command, .shift])

                Button("Export ADIF 3.1.4…") {
                    vm.exportAdifPanel()
                }
                .keyboardShortcut("e", modifiers: [.command])
            }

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
