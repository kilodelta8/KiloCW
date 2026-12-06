// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AppKit
import SwiftUI

final class KiloCWAppDelegate: NSObject, NSApplicationDelegate {
    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        NSApp.appearance = NSAppearance(named: .darkAqua)
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}

@main
struct KiloCWApp: App {
    @NSApplicationDelegateAdaptor(KiloCWAppDelegate.self) var appDelegate
    @StateObject private var vm = EngineViewModel()

    var body: some Scene {
        WindowGroup("KiloCW") {
            ContentView(vm: vm)
                .frame(minWidth: 1080, minHeight: 600)
        }
        .defaultSize(width: 1280, height: 720)
        .windowStyle(.titleBar)
        .commands {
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

                Button("Toggle Test Signal") {
                    vm.toggleTestSignal()
                }
                .keyboardShortcut("t", modifiers: [.command, .shift])

                Button("Toggle Simulated KiloCW Keyer") {
                    vm.toggleSimulatedKiloCwKeyer()
                }
                .keyboardShortcut("k", modifiers: [.command, .shift])

                Divider()

                Button("Export Session Transcript (PDF)…") {
                    vm.exportChatPdf()
                }
                .keyboardShortcut("p", modifiers: [.command, .shift])

                Button("Export ADIF 3.1.4…") {
                    vm.exportAdifPanel()
                }
                .keyboardShortcut("e", modifiers: [.command])
            }
        }
    }
}
