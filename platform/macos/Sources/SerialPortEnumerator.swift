// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import Foundation
import IOKit
import IOKit.serial

struct SerialPortInfo: Identifiable, Hashable {
    let path: String
    let name: String
    let usbVendorID: UInt16
    let usbProductID: UInt16
    let productName: String

    var id: String { path }

    var displayLabel: String {
        if !productName.isEmpty {
            return "\(productName) (\(name))"
        }
        return name
    }
}

enum SerialPortEnumerator {
    /// Discovers macOS callout serial ports (`/dev/cu.*`) along with USB VID/PID and Product Name via IOKit.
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
                            let vid = uint16Property(service: service, key: "idVendor") ?? 0
                            let pid = uint16Property(service: service, key: "idProduct") ?? 0
                            let prod = stringProperty(service: service, key: "USB Product Name")
                                ?? stringProperty(service: service, key: "Product Name")
                                ?? ""
                            found.append(SerialPortInfo(
                                path: cfPath,
                                name: short,
                                usbVendorID: vid,
                                usbProductID: pid,
                                productName: prod
                            ))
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
                    found.append(SerialPortInfo(
                        path: full,
                        name: entry,
                        usbVendorID: 0,
                        usbProductID: 0,
                        productName: ""
                    ))
                }
            }
        }

        // Prioritize KiloCW Keyer Hub (0x1209:0x4B43 or Espressif ESP32-S3 0x303A), then USB serial adapters
        return found.sorted { a, b in
            let aKc = (a.usbVendorID == 0x1209 && a.usbProductID == 0x4B43) || a.usbVendorID == 0x303A ||
                a.productName.localizedCaseInsensitiveContains("kilocw") ||
                a.productName.localizedCaseInsensitiveContains("kd8ufz")
            let bKc = (b.usbVendorID == 0x1209 && b.usbProductID == 0x4B43) || b.usbVendorID == 0x303A ||
                b.productName.localizedCaseInsensitiveContains("kilocw") ||
                b.productName.localizedCaseInsensitiveContains("kd8ufz")
            if aKc != bKc { return aKc }
            let aUsb = a.usbVendorID != 0 || a.name.localizedCaseInsensitiveContains("usb")
            let bUsb = b.usbVendorID != 0 || b.name.localizedCaseInsensitiveContains("usb")
            if aUsb != bUsb { return aUsb }
            return a.name < b.name
        }
    }

    private static func uint16Property(service: io_registry_entry_t, key: String) -> UInt16? {
        guard let prop = IORegistryEntrySearchCFProperty(
            service,
            kIOServicePlane,
            key as CFString,
            kCFAllocatorDefault,
            IOOptionBits(kIORegistryIterateRecursively | kIORegistryIterateParents)
        ) else {
            return nil
        }
        if let num = prop as? NSNumber {
            return num.uint16Value
        }
        return nil
    }

    private static func stringProperty(service: io_registry_entry_t, key: String) -> String? {
        guard let prop = IORegistryEntrySearchCFProperty(
            service,
            kIOServicePlane,
            key as CFString,
            kCFAllocatorDefault,
            IOOptionBits(kIORegistryIterateRecursively | kIORegistryIterateParents)
        ) else {
            return nil
        }
        return prop as? String
    }
}

/// Live IOKit USB serial hot-plug monitor (notifies on arrival & removal of `/dev/cu.*` devices).
final class SerialHotPlugMonitor {
    private var notifyPort: IONotificationPortRef?
    private var addedIter: io_iterator_t = 0
    private var removedIter: io_iterator_t = 0
    private var onChange: (() -> Void)?

    func start(onChange: @escaping () -> Void) {
        stop()
        self.onChange = onChange

        guard let port = IONotificationPortCreate(kIOMainPortDefault) else { return }
        notifyPort = port
        IONotificationPortSetDispatchQueue(port, DispatchQueue.main)

        let selfPtr = Unmanaged.passUnretained(self).toOpaque()

        if let matchAdd: NSMutableDictionary = IOServiceMatching(kIOSerialBSDServiceValue) {
            matchAdd[kIOSerialBSDTypeKey] = kIOSerialBSDAllTypes
            let kr = IOServiceAddMatchingNotification(
                port,
                kIOFirstMatchNotification,
                matchAdd,
                Self.callback,
                selfPtr,
                &addedIter
            )
            if kr == KERN_SUCCESS {
                Self.drainIterator(addedIter)
            }
        }

        if let matchRem: NSMutableDictionary = IOServiceMatching(kIOSerialBSDServiceValue) {
            matchRem[kIOSerialBSDTypeKey] = kIOSerialBSDAllTypes
            let kr = IOServiceAddMatchingNotification(
                port,
                kIOTerminatedNotification,
                matchRem,
                Self.callback,
                selfPtr,
                &removedIter
            )
            if kr == KERN_SUCCESS {
                Self.drainIterator(removedIter)
            }
        }
    }

    func stop() {
        if addedIter != 0 {
            IOObjectRelease(addedIter)
            addedIter = 0
        }
        if removedIter != 0 {
            IOObjectRelease(removedIter)
            removedIter = 0
        }
        if let port = notifyPort {
            IONotificationPortDestroy(port)
            notifyPort = nil
        }
        onChange = nil
    }

    private static let callback: IOServiceMatchingCallback = { refcon, iterator in
        SerialHotPlugMonitor.drainIterator(iterator)
        guard let refcon = refcon else { return }
        let monitor = Unmanaged<SerialHotPlugMonitor>.fromOpaque(refcon).takeUnretainedValue()
        monitor.onChange?()
    }

    private static func drainIterator(_ iterator: io_iterator_t) {
        var obj = IOIteratorNext(iterator)
        while obj != 0 {
            IOObjectRelease(obj)
            obj = IOIteratorNext(iterator)
        }
    }

    deinit {
        stop()
    }
}
