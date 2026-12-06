//---------------------------------------------
// @file: platform/macos/Sources/SerialPortEnumerator.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: IOKit USB serial callout port enumerator and live arrival/removal hot-plug monitor for hardware CW keyers.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import Foundation
import IOKit
import IOKit.serial

/// @brief Metadata describing a discovered macOS BSD callout serial port (`/dev/cu.*`) and its parent USB device.
struct SerialPortInfo: Identifiable, Hashable {
    // MARK: - Device Properties

    /// @brief Full POSIX callout path (e.g., `/dev/cu.usbmodem14101`).
    let path: String
    /// @brief Basename component of `path` (e.g., `cu.usbmodem14101`).
    let name: String
    /// @brief USB Vendor ID (`idVendor`) traversed from parent IOKit registry entries, or `0` if non-USB.
    let usbVendorID: UInt16
    /// @brief USB Product ID (`idProduct`) traversed from parent IOKit registry entries, or `0` if non-USB.
    let usbProductID: UInt16
    /// @brief Human-readable USB product string from IOKit, or empty string if unavailable.
    let productName: String

    // MARK: - Derived Display Identifiers

    /// @brief Stable `Identifiable` key backed by the unique device path.
    var id: String { path }

    /// @brief Operator-facing label combining the USB product string (when known) with the short callout name.
    var displayLabel: String {
        if !productName.isEmpty {
            return "\(productName) (\(name))"
        }
        return name
    }
}

/// @brief Stateless IOKit + `/dev` serial port discovery utility prioritizing KiloCW and USB keyer hardware.
enum SerialPortEnumerator {
    /// @brief Discovers macOS callout serial ports (`/dev/cu.*`) along with USB VID/PID and Product Name via IOKit.
    ///        Falls back to scanning `/dev` for any callout nodes missed by IOKit, then sorts results with
    ///        KiloCW Keyer Hub / ESP32-S3 devices first, followed by generic USB serial adapters, then others.
    /// @return Sorted array of unique `SerialPortInfo` descriptors.
    static func listPorts() -> [SerialPortInfo] {
        var found: [SerialPortInfo] = []
        var seen = Set<String>()

        // Primary pass: query IOKit registry for all IOSerialBSDClient services to obtain rich USB metadata.
        if let matching: NSMutableDictionary = IOServiceMatching(kIOSerialBSDServiceValue) {
            matching[kIOSerialBSDTypeKey] = kIOSerialBSDAllTypes
            var iterator: io_iterator_t = 0
            if IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) == KERN_SUCCESS {
                defer { IOObjectRelease(iterator) }
                var service = IOIteratorNext(iterator)
                while service != 0 {
                    // Always release each retained io_object_t before advancing the iterator.
                    defer {
                        IOObjectRelease(service)
                        service = IOIteratorNext(iterator)
                    }
                    // Extract the `/dev/cu.*` callout path and walk parent USB nodes for VID/PID/Product Name.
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

        // Fallback scan of /dev/cu.* to catch virtual or non-standard serial nodes not enumerated above.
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

        // Prioritize KiloCW Keyer Hub (0x1209:0x4B43 or Espressif ESP32-S3 0x303A), then USB serial adapters, then lexical order.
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

    /// @brief Recursively searches parent IOKit registry entries in `kIOServicePlane` for an unsigned 16-bit integer property.
    /// @param service Starting `IOSerialBSDClient` registry entry handle.
    /// @param key IOKit property key (e.g., `"idVendor"` or `"idProduct"`).
    /// @return `UInt16` value if found as an `NSNumber`, otherwise `nil`.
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

    /// @brief Recursively searches parent IOKit registry entries in `kIOServicePlane` for a string property.
    /// @param service Starting `IOSerialBSDClient` registry entry handle.
    /// @param key IOKit property key (e.g., `"USB Product Name"` or `"Product Name"`).
    /// @return `String` value if present, otherwise `nil`.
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

/// @brief Live IOKit USB serial hot-plug monitor notifying on arrival (`kIOFirstMatchNotification`)
///        and removal (`kIOTerminatedNotification`) of `/dev/cu.*` serial devices.
final class SerialHotPlugMonitor {
    // MARK: - IOKit Notification State

    /// @brief IOKit notification port bound to `DispatchQueue.main`.
    private var notifyPort: IONotificationPortRef?
    /// @brief Armed IOKit iterator tracking newly attached `IOSerialBSDClient` devices.
    private var addedIter: io_iterator_t = 0
    /// @brief Armed IOKit iterator tracking unplugged/terminated `IOSerialBSDClient` devices.
    private var removedIter: io_iterator_t = 0
    /// @brief Closure invoked on the main queue whenever a serial port arrives or departs.
    private var onChange: (() -> Void)?

    // MARK: - Lifecycle Control

    /// @brief Registers IOKit arrival and termination matching notifications for all BSD serial devices.
    /// @param onChange Callback executed on the main queue whenever USB serial topology changes.
    func start(onChange: @escaping () -> Void) {
        // Tear down any existing notification port before re-registering.
        stop()
        self.onChange = onChange

        guard let port = IONotificationPortCreate(kIOMainPortDefault) else { return }
        notifyPort = port
        // Deliver IOKit C callbacks directly onto the main dispatch queue.
        IONotificationPortSetDispatchQueue(port, DispatchQueue.main)

        // Pass an unretained pointer to `self` as refcon; safe because `stop()` destroys the port in `deinit`.
        let selfPtr = Unmanaged.passUnretained(self).toOpaque()

        // Subscribe to serial device arrival events and drain initial matches to arm future notifications.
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

        // Subscribe to serial device removal events and drain initial iterator to arm future notifications.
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

    /// @brief Releases IOKit iterators, destroys the notification port, and clears the change callback.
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

    // MARK: - IOKit C Callback & Iterator Draining

    /// @brief Static C-compatible `IOServiceMatchingCallback` invoked by IOKit when serial devices attach or detach.
    ///        Drains the iterator to re-arm the notification, recovers the `SerialHotPlugMonitor` instance from `refcon`,
    ///        and triggers `onChange`.
    private static let callback: IOServiceMatchingCallback = { refcon, iterator in
        // Draining the iterator is mandatory in IOKit so subsequent hot-plug events continue firing.
        SerialHotPlugMonitor.drainIterator(iterator)
        guard let refcon = refcon else { return }
        let monitor = Unmanaged<SerialHotPlugMonitor>.fromOpaque(refcon).takeUnretainedValue()
        monitor.onChange?()
    }

    /// @brief Iterates through all pending IOKit service handles in `iterator` and releases each to re-arm notifications.
    /// @param iterator IOKit service iterator returned by `IOServiceAddMatchingNotification`.
    private static func drainIterator(_ iterator: io_iterator_t) {
        var obj = IOIteratorNext(iterator)
        while obj != 0 {
            IOObjectRelease(obj)
            obj = IOIteratorNext(iterator)
        }
    }

    /// @brief Ensures all IOKit notification resources are released before deallocation.
    deinit {
        stop()
    }
}
