// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import Foundation
import IOKit
import IOKit.serial

struct SerialPortInfo: Identifiable, Hashable {
    let path: String
    let name: String
    var id: String { path }
}

enum SerialPortEnumerator {
    /// Discovers macOS callout serial ports (`/dev/cu.*`) via IOKit with POSIX `/dev` fallback.
    static func listPorts() -> [SerialPortInfo] {
        var found: [SerialPortInfo] = []
        var seen = Set<String>()

        if let matching: NSMutableDictionary = IOServiceMatching(kIOSerialBSDServiceValue) {
            matching[kIOSerialBSDTypeKey] = kIOSerialBSDAllTypes
            var iterator: io_iterator_t = 0
            if IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) == KERN_SUCCESS {
                defer { IOObjectRelease(iterator) }
                var service = IOIteratorNext(iterator)
                while service != 0 {
                    defer {
                        IOObjectRelease(service)
                        service = IOIteratorNext(iterator)
                    }
                    if let cfPath = IORegistryEntryCreateCFProperty(
                        service,
                        kIOCalloutDeviceKey as CFString,
                        kCFAllocatorDefault,
                        0
                    )?.takeRetainedValue() as? String {
                        if !seen.contains(cfPath) {
                            seen.insert(cfPath)
                            let short = (cfPath as NSString).lastPathComponent
                            found.append(SerialPortInfo(path: cfPath, name: short))
                        }
                    }
                }
            }
        }

        // Fallback scan of /dev/cu.*
        if let entries = try? FileManager.default.contentsOfDirectory(atPath: "/dev") {
            for entry in entries where entry.hasPrefix("cu.") {
                let full = "/dev/\(entry)"
                if !seen.contains(full) {
                    seen.insert(full)
                    found.append(SerialPortInfo(path: full, name: entry))
                }
            }
        }

        // Prioritize USB serial adapters (ESP32-S3 / RP2040 / FTDI / CP210x / CH340)
        return found.sorted { a, b in
            let aUsb = a.name.localizedCaseInsensitiveContains("usb")
            let bUsb = b.name.localizedCaseInsensitiveContains("usb")
            if aUsb != bUsb { return aUsb }
            return a.name < b.name
        }
    }
}
