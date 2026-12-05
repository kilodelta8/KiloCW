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
                .frame(minWidth: 960, minHeight: 580)
        }
        .defaultSize(width: 1180, height: 700)
        .windowStyle(.titleBar)
        .commands {
            CommandGroup(replacing: .newItem) {}
            CommandMenu("CW") {
                Button("Toggle TX Compose") {
                    vm.toggleTxPane()
                }
                .keyboardShortcut("i", modifiers: [.command])

                Button("Abort Transmission") {
                    vm.abortTx()
                }
                .keyboardShortcut(.escape, modifiers: [])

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

                Button("Export ADIF 3.1.4…") {
                    vm.exportAdifPanel()
                }
                .keyboardShortcut("e", modifiers: [.command])
            }
        }
    }
}
