//---------------------------------------------
// @file: platform/macos/Sources/CoreAudioManager.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native macOS CoreAudio device enumeration, 5-tier smart source classification, hot-plug property listeners, standalone AUHAL RX capture, and output-only AVAudioEngine TX/monitor rendering.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AVFoundation
import AudioToolbox
import CoreAudio
import Foundation

/// @brief 5-tier smart audio input classification determining automatic routing priority and UI badge styling.
enum AudioSourceClass: Int, Hashable {
    /// @brief Fallback classification for unrecognized virtual or aggregate devices.
    case unknown = 0
    /// @brief Priority 4/5: Built-in 3.5mm TRRS Line-In or Internal Mac Microphone.
    case builtInTrrs = 1      // Priority 4/5: Built-in 3.5mm TRRS Line-In or Internal Mic
    /// @brief Priority 3: Generic USB audio dongle or class-compliant USB interface.
    case usbRigAudio = 2      // Priority 3: Generic USB Audio Device
    /// @brief Priority 1: Proprietary KiloCW USB Keyer Hub (integrated TRS-USB audio).
    case kiloCwHardware = 3   // Priority 1: Proprietary KiloCW USB Keyer Hub
    /// @brief Priority 2: Supported third-party amateur radio / keyer interface (Digirig, Signalink, WinKeyer, Rig CODEC).
    case thirdPartyRadio = 4  // Priority 2: Supported 3rd-Party Keyer / Radio Interface (Digirig, Signalink, WinKeyer)

    /// @brief Compact uppercase badge text displayed beside the audio device picker in `AudioBarView`.
    var shortBadge: String {
        switch self {
        case .kiloCwHardware: return "P1 • KILOCW HUB"
        case .thirdPartyRadio: return "P2 • RIG INTERFACE"
        case .usbRigAudio: return "P3 • USB AUDIO"
        case .builtInTrrs: return "P4 • 3.5mm TRRS"
        case .unknown: return "AUDIO INPUT"
        }
    }

    /// @brief Detailed tooltip and Settings description explaining the active routing tier.
    var descriptionText: String {
        switch self {
        case .kiloCwHardware: return "Priority 1 — Proprietary KiloCW USB Keyer Hub (TRS-USB)"
        case .thirdPartyRadio: return "Priority 2 — Supported 3rd-Party Radio / Keyer Interface (Digirig / Signalink / WinKeyer)"
        case .usbRigAudio: return "Priority 3 — Generic USB Audio Device"
        case .builtInTrrs: return "Priority 4/5 — Built-in 3.5mm External Line-In / Internal Microphone"
        case .unknown: return "Audio Input Device"
        }
    }
}

/// @brief Immutable descriptor for an available macOS CoreAudio input device and its routing classification.
struct AudioInputDevice: Identifiable, Hashable {
    // MARK: - CoreAudio Metadata

    /// @brief Native CoreAudio `AudioDeviceID` used when binding the input AudioUnit.
    let deviceID: AudioDeviceID
    /// @brief Persistent CoreAudio UID string (often embeds USB VID/PID identifiers).
    let uid: String
    /// @brief Display name shown in the device picker (annotated with `(3.5mm Line-In)` when appropriate).
    let name: String
    /// @brief Nominal hardware sample rate in Hz reported by CoreAudio.
    let sampleRate: Double
    /// @brief Classified smart source tier (`kiloCwHardware`, `thirdPartyRadio`, `usbRigAudio`, `builtInTrrs`, `unknown`).
    let sourceClass: AudioSourceClass
    /// @brief `true` when this device represents Priority 4 (3.5mm external mic / line-in jack).
    let isExternalLineIn: Bool     // Priority 4: 3.5mm external mic / line-in jack
    /// @brief `true` when this device is Priority 5 (Mac built-in internal mic where live speaker monitor defaults OFF).
    let isInternalLaptopMic: Bool  // Priority 5: Mac's built-in internal microphone (monitor defaults OFF)

    // MARK: - Derived Identity & Priority Helpers

    /// @brief Stable `Identifiable` key backed by `deviceID`.
    var id: AudioDeviceID { deviceID }

    /// @brief Numeric routing rank (1 = highest priority KiloCW Hub, 6 = unknown fallback).
    var priorityRank: Int {
        switch sourceClass {
        case .kiloCwHardware: return 1
        case .thirdPartyRadio: return 2
        case .usbRigAudio: return 3
        case .builtInTrrs: return isExternalLineIn ? 4 : 5
        case .unknown: return 6
        }
    }

    /// @brief Concise badge reflecting exact 5-tier audio routing priority (differentiating P4 Line-In vs P5 Built-In Mic).
    var activeBadgeLabel: String {
        if sourceClass == .builtInTrrs {
            return isExternalLineIn ? "P4 • 3.5mm LINE-IN" : "P5 • BUILT-IN MIC"
        }
        return sourceClass.shortBadge
    }
}

/// @brief Real-time audio-thread state container for the standalone CoreAudio `AUHAL` input callback.
///        Pre-allocates interleaved 32-bit Float render storage and mono downmix scratch space so steady-state
///        `AudioUnitRender` callbacks perform zero heap allocations.
private final class AUHALInputContext {
    /// @brief Active `kAudioUnitSubType_HALOutput` CoreAudio unit instance.
    let audioUnit: AudioUnit
    /// @brief Opaque handle to `libkilocw_core` receiving downmixed mono Float32 RX audio (DSP + monitor ring).
    let engineHandle: OpaquePointer
    /// @brief Hardware native sample rate in Hz (`mSampleRate`) queried from bus 1 input scope.
    let sampleRate: Double
    /// @brief Hardware native channel count (`mChannelsPerFrame`) queried from bus 1 input scope.
    let channelCount: UInt32
    /// @brief Current frame capacity of `interleavedBuffer` and `monoBuffer`.
    private(set) var capacityFrames: Int
    /// @brief Pre-allocated interleaved Float32 render buffer (`capacityFrames * channelCount` floats).
    private(set) var interleavedBuffer: UnsafeMutablePointer<Float>
    /// @brief Pre-allocated mono Float32 downmix buffer (`capacityFrames` floats).
    private(set) var monoBuffer: UnsafeMutablePointer<Float>

    /// @brief Allocates render and mono downmix scratch buffers for the AUHAL input stream.
    /// @param audioUnit Configured `AUHAL` `AudioComponentInstance`.
    /// @param engineHandle Valid `libkilocw_core` C ABI handle.
    /// @param sampleRate Native hardware sample rate in Hz.
    /// @param channelCount Native hardware channel count.
    /// @param initialFrames Initial frame capacity (at least 4096 frames).
    init(
        audioUnit: AudioUnit,
        engineHandle: OpaquePointer,
        sampleRate: Double,
        channelCount: UInt32,
        initialFrames: Int
    ) {
        self.audioUnit = audioUnit
        self.engineHandle = engineHandle
        self.sampleRate = sampleRate
        self.channelCount = max(channelCount, 1)
        let cap = max(initialFrames, 4096)
        self.capacityFrames = cap
        self.interleavedBuffer = UnsafeMutablePointer<Float>.allocate(capacity: cap * Int(self.channelCount))
        self.monoBuffer = UnsafeMutablePointer<Float>.allocate(capacity: cap)
    }

    /// @brief Ensures scratch buffers can hold at least `frames` frames (rare fallback if driver raises slice size).
    /// @param frames Requested frame count from `AURenderCallback`.
    func ensureCapacity(frames: Int) {
        guard frames > capacityFrames else { return }
        interleavedBuffer.deallocate()
        monoBuffer.deallocate()
        capacityFrames = frames
        interleavedBuffer = UnsafeMutablePointer<Float>.allocate(capacity: frames * Int(channelCount))
        monoBuffer = UnsafeMutablePointer<Float>.allocate(capacity: frames)
    }

    /// @brief Frees pre-allocated CoreAudio render and mono downmix scratch buffers.
    deinit {
        interleavedBuffer.deallocate()
        monoBuffer.deallocate()
    }
}

/// @brief Native macOS CoreAudio manager handling device enumeration, live hot-plug listeners,
///        standalone `AUHAL` (`kAudioUnitSubType_HALOutput`) RX capture, and output-only `AVAudioEngine`
///        TX sidetone / speaker monitor rendering.
///        - Full CoreAudio input enumeration (built-in mic, 3.5mm external line-in, USB, KiloCW TRS-USB).
///        - Live hot-plug monitoring for USB devices, default input switches, and 3.5mm TRRS jack insertion.
///        - Standalone CoreAudio `AUHAL` input capture (bus 1) + separate output-only `AVAudioSourceNode` rendering.
final class CoreAudioManager {
    // MARK: - Audio Pipelines (Output-Only AVAudioEngine + Standalone AUHAL Input)

    /// @brief Dedicated output-only `AVAudioEngine` (`AVAudioSourceNode` -> `mainMixerNode` -> `outputNode`)
    ///        driving real-time TX sidetone and RX speaker monitor pass-through without ever accessing `inputNode`.
    private let outputEngine = AVAudioEngine()
    /// @brief Pull-mode render node invoking `kilocw_render_tx_audio` on the CoreAudio IO thread.
    private var sourceNode: AVAudioSourceNode?
    /// @brief Tracks whether `outputEngine` is currently running.
    private var outputRunning = false

    /// @brief Standalone CoreAudio `AUHAL` (`kAudioUnitSubType_HALOutput`) instance capturing RX audio on Bus 1.
    private var inputAudioUnit: AudioComponentInstance?
    /// @brief Retained opaque pointer to `AUHALInputContext` owned while `inputAudioUnit` is active.
    private var inputContextRef: UnsafeMutableRawPointer?
    /// @brief Tracks whether the standalone `AUHAL` input unit is currently started.
    private var inputRunning = false

    // MARK: - Core Engine Handle & CoreAudio Property Listeners

    /// @brief Opaque handle to the C++ `libkilocw_core` DSP engine instance.
    private var engineHandle: OpaquePointer?
    /// @brief System-level listener for `kAudioHardwarePropertyDevices` (USB plug/unplug events).
    private var deviceListListener: AudioObjectPropertyListenerBlock?
    /// @brief System-level listener for `kAudioHardwarePropertyDefaultInputDevice` changes.
    private var defaultInputListener: AudioObjectPropertyListenerBlock?
    /// @brief Per-device `kAudioDevicePropertyDataSource` listeners detecting 3.5mm TRRS jack insertion/removal.
    private var dataSourceListeners: [(AudioDeviceID, AudioObjectPropertyListenerBlock)] = []

    // MARK: - Built-In CoreAudio FourCC Data Source Constants

    // FourCC data source codes on macOS CoreAudio built-in inputs
    private static let fourCCInternalMic: UInt32 = 0x696D6963  // 'imic'
    private static let fourCCExternalMic: UInt32 = 0x656D6963  // 'emic'
    private static let fourCCLineIn: UInt32 = 0x6C696E65       // 'line'

    // MARK: - Engine Attachment & Hot-Plug Listeners

    /// @brief Binds the C++ `libkilocw_core` engine pointer used by real-time input/output audio callbacks.
    /// @param engineHandle Valid opaque pointer returned by `kilocw_create`.
    func attach(engineHandle: OpaquePointer) {
        self.engineHandle = engineHandle
    }

    /// @brief Registers CoreAudio listeners for USB plug/unplug, default input changes, and 3.5mm jack state changes.
    /// @param onChange Main-queue callback triggered whenever available devices, default input, or jack state changes.
    func startDeviceChangeMonitoring(onChange: @escaping () -> Void) {
        // Clear any previously installed listener blocks before re-subscribing.
        stopDeviceChangeMonitoring()

        // Listener 1: System hardware device list changes (USB interface attach/detach).
        let devicesBlock: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
            DispatchQueue.main.async {
                // Rebind per-device built-in data source listeners in case device IDs changed.
                self?.rebindBuiltInDataSourceListeners(onChange: onChange)
                onChange()
            }
        }
        var devAddr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDevices,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        if AudioObjectAddPropertyListenerBlock(
            AudioObjectID(kAudioObjectSystemObject),
            &devAddr,
            DispatchQueue.main,
            devicesBlock
        ) == noErr {
            deviceListListener = devicesBlock
        }

        // Listener 2: System default input device switches (e.g., macOS Sound Settings change).
        let defInBlock: AudioObjectPropertyListenerBlock = { _, _ in
            DispatchQueue.main.async {
                onChange()
            }
        }
        var defInAddr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultInputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        if AudioObjectAddPropertyListenerBlock(
            AudioObjectID(kAudioObjectSystemObject),
            &defInAddr,
            DispatchQueue.main,
            defInBlock
        ) == noErr {
            defaultInputListener = defInBlock
        }

        // Listener 3: Built-in input data source selectors (detects 3.5mm TRRS plug/unplug on Intel/Apple Silicon).
        rebindBuiltInDataSourceListeners(onChange: onChange)
    }

    /// @brief Tears down and re-attaches `kAudioDevicePropertyDataSource` listeners on all built-in input devices.
    /// @param onChange Main-queue callback invoked when a built-in jack switches between `'imic'` and `'emic'`/`'line'`.
    private func rebindBuiltInDataSourceListeners(onChange: @escaping () -> Void) {
        // Clear previous per-device data source listeners before enumerating current built-in devices.
        var dsAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDataSource,
            mScope: kAudioDevicePropertyScopeInput,
            mElement: kAudioObjectPropertyElementMain
        )
        for (devID, block) in dataSourceListeners {
            _ = AudioObjectRemovePropertyListenerBlock(devID, &dsAddr, DispatchQueue.main, block)
        }
        dataSourceListeners.removeAll()

        // Attach to built-in input devices so 3.5mm TRRS jack insertion/removal triggers instant update.
        for dev in Self.listInputDevices() where dev.sourceClass == .builtInTrrs {
            if AudioObjectHasProperty(dev.deviceID, &dsAddr) {
                let block: AudioObjectPropertyListenerBlock = { _, _ in
                    DispatchQueue.main.async {
                        onChange()
                    }
                }
                if AudioObjectAddPropertyListenerBlock(dev.deviceID, &dsAddr, DispatchQueue.main, block) == noErr {
                    dataSourceListeners.append((dev.deviceID, block))
                }
            }
        }
    }

    /// @brief Unregisters all active CoreAudio system and per-device property listener blocks.
    func stopDeviceChangeMonitoring() {
        if let block = deviceListListener {
            var addr = AudioObjectPropertyAddress(
                mSelector: kAudioHardwarePropertyDevices,
                mScope: kAudioObjectPropertyScopeGlobal,
                mElement: kAudioObjectPropertyElementMain
            )
            _ = AudioObjectRemovePropertyListenerBlock(AudioObjectID(kAudioObjectSystemObject), &addr, DispatchQueue.main, block)
            deviceListListener = nil
        }
        if let block = defaultInputListener {
            var addr = AudioObjectPropertyAddress(
                mSelector: kAudioHardwarePropertyDefaultInputDevice,
                mScope: kAudioObjectPropertyScopeGlobal,
                mElement: kAudioObjectPropertyElementMain
            )
            _ = AudioObjectRemovePropertyListenerBlock(AudioObjectID(kAudioObjectSystemObject), &addr, DispatchQueue.main, block)
            defaultInputListener = nil
        }
        var dsAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDataSource,
            mScope: kAudioDevicePropertyScopeInput,
            mElement: kAudioObjectPropertyElementMain
        )
        for (devID, block) in dataSourceListeners {
            _ = AudioObjectRemovePropertyListenerBlock(devID, &dsAddr, DispatchQueue.main, block)
        }
        dataSourceListeners.removeAll()
    }

    // MARK: - Device Discovery & 5-Tier Smart Source Classification

    /// @brief Queries CoreAudio HAL for all audio devices exposing at least one input channel and classifies each.
    /// @return Array of `AudioInputDevice` entries with sample rates, transport metadata, and 5-tier priority tags.
    static func listInputDevices() -> [AudioInputDevice] {
        var propAddress = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDevices,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )

        // Step 1: Query total byte size of the system AudioDeviceID array.
        var dataSize: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(
            AudioObjectID(kAudioObjectSystemObject),
            &propAddress,
            0,
            nil,
            &dataSize
        ) == noErr, dataSize > 0 else {
            return []
        }

        // Step 2: Fetch all CoreAudio AudioDeviceIDs currently registered with the HAL.
        let count = Int(dataSize) / MemoryLayout<AudioDeviceID>.size
        var deviceIDs = [AudioDeviceID](repeating: 0, count: count)
        guard AudioObjectGetPropertyData(
            AudioObjectID(kAudioObjectSystemObject),
            &propAddress,
            0,
            nil,
            &dataSize,
            &deviceIDs
        ) == noErr else {
            return []
        }

        // Step 3: Filter to devices with >0 input channels and extract display/routing properties.
        var results: [AudioInputDevice] = []
        for devID in deviceIDs {
            var streamAddr = AudioObjectPropertyAddress(
                mSelector: kAudioDevicePropertyStreamConfiguration,
                mScope: kAudioDevicePropertyScopeInput,
                mElement: kAudioObjectPropertyElementMain
            )
            var streamSize: UInt32 = 0
            guard AudioObjectGetPropertyDataSize(devID, &streamAddr, 0, nil, &streamSize) == noErr,
                  streamSize > 0 else {
                continue
            }

            // Allocate a raw buffer large enough for the variable-length AudioBufferList struct.
            let rawPtr = UnsafeMutableRawPointer.allocate(
                byteCount: Int(streamSize),
                alignment: MemoryLayout<AudioBufferList>.alignment
            )
            defer { rawPtr.deallocate() }
            let bufListPtr = rawPtr.bindMemory(to: AudioBufferList.self, capacity: 1)
            guard AudioObjectGetPropertyData(devID, &streamAddr, 0, nil, &streamSize, bufListPtr) == noErr else {
                continue
            }
            let buffers = UnsafeMutableAudioBufferListPointer(bufListPtr)
            let inputChannels = buffers.reduce(0) { $0 + Int($1.mNumberChannels) }
            if inputChannels == 0 { continue }

            // Query device metadata, transport type, and active built-in data source FourCC.
            let rawName = getStringProperty(deviceID: devID, selector: kAudioObjectPropertyName) ?? "Audio Input \(devID)"
            let uid = getStringProperty(deviceID: devID, selector: kAudioDevicePropertyDeviceUID) ?? "\(devID)"
            let sr = getNominalSampleRate(deviceID: devID) ?? 48000.0
            let transport = getTransportType(deviceID: devID)
            let dataSource = getInputDataSource(deviceID: devID)
            let sourceClass = classifySource(name: rawName, uid: uid, transport: transport)

            // Distinguish Priority 4 (3.5mm external line-in / headset jack) from Priority 5 (internal laptop mic).
            let lower = rawName.lowercased()
            let isExternalJack: Bool = {
                if sourceClass != .builtInTrrs { return false }
                if dataSource == fourCCExternalMic || dataSource == fourCCLineIn {
                    return true
                }
                return lower.contains("external") || lower.contains("line in") ||
                    lower.contains("line-in") || lower.contains("headset") || lower.contains("trrs")
            }()

            let isInternalMic: Bool = (sourceClass == .builtInTrrs) && !isExternalJack

            // Show clear label if Intel Mac switches the built-in device's data source to 3.5mm jack.
            let displayName: String
            if isExternalJack && !lower.contains("external") && !lower.contains("line") {
                displayName = "\(rawName) (3.5mm Line-In)"
            } else {
                displayName = rawName
            }

            results.append(AudioInputDevice(
                deviceID: devID,
                uid: uid,
                name: displayName,
                sampleRate: sr,
                sourceClass: sourceClass,
                isExternalLineIn: isExternalJack,
                isInternalLaptopMic: isInternalMic
            ))
        }
        return results
    }

    /// @brief Selects the highest-priority input device automatically using the strict 5-tier priority chain:
    ///        1. Proprietary KiloCW USB Keyer Hub
    ///        2. Supported 3rd-Party Keyer / Radio Interface (Digirig, Signalink, WinKeyer, Rig USB CODEC)
    ///        3. Generic USB Audio Device
    ///        4. 3.5mm External Line-In / TRRS Headset Jack
    ///        5. Built-In Internal Microphone (final fallback, preferring macOS default input)
    /// @param devices Candidate input devices enumerated by `listInputDevices()`.
    /// @return Highest-priority `AudioInputDevice`, or `nil` when `devices` is empty.
    static func preferredFallbackDevice(from devices: [AudioInputDevice]) -> AudioInputDevice? {
        if let kc = devices.first(where: { $0.sourceClass == .kiloCwHardware }) {
            return kc
        }
        if let radio = devices.first(where: { $0.sourceClass == .thirdPartyRadio }) {
            return radio
        }
        if let usb = devices.first(where: { $0.sourceClass == .usbRigAudio }) {
            return usb
        }
        if let extJack = devices.first(where: { $0.isExternalLineIn }) {
            return extJack
        }
        let defID = defaultInputDeviceID()
        if let defDev = devices.first(where: { $0.deviceID == defID }) {
            return defDev
        }
        if let builtIn = devices.first(where: { $0.sourceClass == .builtInTrrs }) {
            return builtIn
        }
        return devices.first
    }

    /// @brief Classifies an input device into `AudioSourceClass` by matching name, UID (VID/PID), and CoreAudio transport.
    /// @param name CoreAudio device name (`kAudioObjectPropertyName`).
    /// @param uid CoreAudio device UID (`kAudioDevicePropertyDeviceUID`).
    /// @param transport CoreAudio `kAudioDevicePropertyTransportType` FourCC code.
    /// @return Matched `AudioSourceClass` tier.
    private static func classifySource(name: String, uid: String, transport: UInt32) -> AudioSourceClass {
        let lowerName = name.lowercased()
        let lowerUid = uid.lowercased()

        // Priority 1: Proprietary KiloCW USB Keyer Hub (name match or VID 0x1209 / PID 0x4B43 in UID).
        if lowerName.contains("kilocw") || lowerUid.contains("kilocw") ||
            lowerName.contains("kd8ufz") ||
            (lowerUid.contains("1209") && lowerUid.contains("4b43")) {
            return .kiloCwHardware
        }

        // Priority 2: Supported 3rd-Party Keyer / Radio Interfaces (Digirig, Signalink, WinKeyer, Rig CODECs).
        if lowerName.contains("digirig") ||
            lowerName.contains("signalink") ||
            lowerName.contains("winkeyer") ||
            lowerName.contains("usb pnp sound") ||
            lowerName.contains("usb audio codec") ||
            lowerName.contains("burr-brown") ||
            lowerName.contains("ic-705") ||
            lowerName.contains("ic-7300") {
            return .thirdPartyRadio
        }

        // Priority 3: Generic USB Audio Device.
        if transport == kAudioDeviceTransportTypeUSB || lowerName.contains("usb") {
            return .usbRigAudio
        }

        // Priority 4/5: Built-in 3.5mm TRRS Line-In or Internal Microphone.
        if transport == kAudioDeviceTransportTypeBuiltIn {
            return .builtInTrrs
        }

        return .unknown
    }

    // MARK: - Low-Level CoreAudio HAL Property Accessors

    /// @brief Queries macOS for the current system default input `AudioDeviceID`.
    /// @return Active default input `AudioDeviceID`, or `0` on error.
    static func defaultInputDeviceID() -> AudioDeviceID {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultInputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var devID: AudioDeviceID = 0
        var size = UInt32(MemoryLayout<AudioDeviceID>.size)
        _ = AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size, &devID)
        return devID
    }

    /// @brief Reads `kAudioDevicePropertyDataSource` on the input scope to distinguish `'imic'`, `'emic'`, and `'line'`.
    /// @param deviceID Target CoreAudio device ID.
    /// @return FourCC data source code, or `0` if unsupported by the device.
    private static func getInputDataSource(deviceID: AudioDeviceID) -> UInt32 {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDataSource,
            mScope: kAudioDevicePropertyScopeInput,
            mElement: kAudioObjectPropertyElementMain
        )
        guard AudioObjectHasProperty(deviceID, &addr) else { return 0 }
        var source: UInt32 = 0
        var size = UInt32(MemoryLayout<UInt32>.size)
        _ = AudioObjectGetPropertyData(deviceID, &addr, 0, nil, &size, &source)
        return source
    }

    /// @brief Reads `kAudioDevicePropertyTransportType` (e.g., USB vs Built-In) for a CoreAudio device.
    /// @param deviceID Target CoreAudio device ID.
    /// @return CoreAudio transport FourCC, or `kAudioDeviceTransportTypeUnknown` on failure.
    private static func getTransportType(deviceID: AudioDeviceID) -> UInt32 {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyTransportType,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var transport: UInt32 = kAudioDeviceTransportTypeUnknown
        var size = UInt32(MemoryLayout<UInt32>.size)
        _ = AudioObjectGetPropertyData(deviceID, &addr, 0, nil, &size, &transport)
        return transport
    }

    /// @brief Fetches a `CFString` property from a CoreAudio device object and bridges it safely to Swift `String`.
    /// @param deviceID Target CoreAudio device ID.
    /// @param selector CoreAudio property selector (e.g., `kAudioObjectPropertyName` or `kAudioDevicePropertyDeviceUID`).
    /// @return Bridged `String` value, or `nil` if the query fails.
    private static func getStringProperty(deviceID: AudioDeviceID, selector: AudioObjectPropertySelector) -> String? {
        var addr = AudioObjectPropertyAddress(
            mSelector: selector,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var cfStr: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        guard AudioObjectGetPropertyData(deviceID, &addr, 0, nil, &size, &cfStr) == noErr,
              let value = cfStr?.takeUnretainedValue() else {
            return nil
        }
        return value as String
    }

    /// @brief Queries `kAudioDevicePropertyNominalSampleRate` for a CoreAudio device.
    /// @param deviceID Target CoreAudio device ID.
    /// @return Nominal sample rate in Hz, or `nil` on error.
    private static func getNominalSampleRate(deviceID: AudioDeviceID) -> Double? {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyNominalSampleRate,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var rate: Float64 = 48000.0
        var size = UInt32(MemoryLayout<Float64>.size)
        guard AudioObjectGetPropertyData(deviceID, &addr, 0, nil, &size, &rate) == noErr else {
            return nil
        }
        return rate
    }

    // MARK: - Output Engine (TX Sidetone & Live RX Speaker Pass-Through)

    /// @brief Starts the `AVAudioEngine` output pipeline with an `AVAudioSourceNode` pulling mono Float32 samples
    ///        from `kilocw_render_tx_audio` (mixes TX sidetone, test tone, and RX speaker pass-through).
    /// @return `true` if output audio started (or was already running); `false` on initialization failure.
    func startOutput() -> Bool {
        if outputRunning { return true }
        guard let handle = engineHandle else { return false }

        var objcError: NSError?
        var started = false
        let noObjCException = KiloCWTryCatchObjC({
            let mainMixer = self.outputEngine.mainMixerNode
            let outFormat = self.outputEngine.outputNode.outputFormat(forBus: 0)
            let sr = outFormat.sampleRate > 0 ? outFormat.sampleRate : 48000.0
            guard let monoFormat = AVAudioFormat(
                commonFormat: .pcmFormatFloat32,
                sampleRate: sr,
                channels: 1,
                interleaved: false
            ) else {
                return
            }

            let node = AVAudioSourceNode(format: monoFormat) { _, _, frameCount, audioBufferList -> OSStatus in
                let abl = UnsafeMutableAudioBufferListPointer(audioBufferList)
                guard let first = abl.first,
                      let ptr = first.mData?.assumingMemoryBound(to: Float.self) else {
                    return noErr
                }
                kilocw_render_tx_audio(handle, ptr, Int(frameCount), Int32(sr))
                return noErr
            }

            self.sourceNode = node
            self.outputEngine.attach(node)
            self.outputEngine.connect(node, to: mainMixer, format: monoFormat)
            self.outputEngine.prepare()

            do {
                try self.outputEngine.start()
                self.outputRunning = true
                started = true
            } catch {
                self.outputRunning = false
                started = false
            }
        }, &objcError)

        if !noObjCException {
            NSLog("KiloCW CoreAudio Output ObjC exception: %@", objcError?.localizedDescription ?? "unknown")
            outputRunning = false
            return false
        }
        return started
    }

    /// @brief Halts `outputEngine` and detaches the `AVAudioSourceNode` render callback safely.
    func stopOutput() {
        guard outputRunning else { return }
        _ = KiloCWTryCatchObjC({
            self.outputEngine.stop()
            if let node = self.sourceNode {
                self.outputEngine.detach(node)
                self.sourceNode = nil
            }
        }, nil)
        outputRunning = false
    }

    // MARK: - Standalone CoreAudio AUHAL Input (Low-Latency RX Audio Capture)

    /// @brief Real-time CoreAudio `AUHAL` input callback (`kAudioOutputUnitProperty_SetInputCallback`).
    ///        Renders Bus 1 hardware audio via `AudioUnitRender` into 32-bit Float PCM, downmixes multi-channel
    ///        buffers to mono `Float`, and feeds `libkilocw_core` (`kilocw_process_rx_audio`, which drives both
    ///        the C++ DSP pipeline at the hardware `mSampleRate` and the lock-free speaker monitor ring buffer).
    private static let auhalInputCallback: AURenderCallback = {
        inRefCon, ioActionFlags, inTimeStamp, _, inNumberFrames, _ in
        let ctx = Unmanaged<AUHALInputContext>.fromOpaque(inRefCon).takeUnretainedValue()
        let frames = Int(inNumberFrames)
        guard frames > 0 else { return noErr }
        ctx.ensureCapacity(frames: frames)

        let chCount = Int(ctx.channelCount)
        let byteSize = UInt32(frames * chCount * MemoryLayout<Float>.size)
        var bufferList = AudioBufferList(
            mNumberBuffers: 1,
            mBuffers: AudioBuffer(
                mNumberChannels: ctx.channelCount,
                mDataByteSize: byteSize,
                mData: UnsafeMutableRawPointer(ctx.interleavedBuffer)
            )
        )

        // Pull captured samples from AUHAL Bus 1 (input element).
        let status = AudioUnitRender(
            ctx.audioUnit,
            ioActionFlags,
            inTimeStamp,
            1,
            inNumberFrames,
            &bufferList
        )
        guard status == noErr else { return status }

        // Downmix interleaved Float32 channels to mono Float and feed C++ DSP + monitor ring buffer.
        if chCount <= 1 {
            kilocw_process_rx_audio(ctx.engineHandle, ctx.interleavedBuffer, frames)
        } else {
            let invCh = 1.0 / Float(chCount)
            let src = ctx.interleavedBuffer
            let dst = ctx.monoBuffer
            for i in 0..<frames {
                var sum: Float = 0.0
                let base = i * chCount
                for ch in 0..<chCount {
                    sum += src[base + ch]
                }
                dst[i] = sum * invCh
            }
            kilocw_process_rx_audio(ctx.engineHandle, dst, frames)
        }
        return noErr
    }

    /// @brief Builds an `NSError` describing a failed CoreAudio `AUHAL` operation and its `OSStatus` code.
    /// @param step Human-readable description of the failing CoreAudio setup step.
    /// @param status `OSStatus` returned by AudioToolbox / CoreAudio.
    /// @return Structured `NSError` under `org.kilocw.CoreAudio`.
    private static func makeCoreAudioError(_ step: String, status: OSStatus) -> NSError {
        NSError(
            domain: "org.kilocw.CoreAudio",
            code: Int(status),
            userInfo: [NSLocalizedDescriptionKey: "\(step) (OSStatus \(status))"]
        )
    }

    /// @brief Instantiates and starts a standalone CoreAudio `AUHAL` (`kAudioUnitSubType_HALOutput`) unit
    ///        bound to `deviceID` (input enabled on Bus 1, output disabled on Bus 0).
    ///        Reads the hardware's native `mSampleRate` and `mChannelsPerFrame` from Bus 1 input scope,
    ///        configures 32-bit `Float` PCM at that exact sample rate and channel count on Bus 1 output scope,
    ///        registers `kAudioOutputUnitProperty_SetInputCallback`, initializes, and starts the AUHAL.
    /// @param deviceID CoreAudio `AudioDeviceID` to capture from (`0` resolves to system default input).
    /// @return `.success(sampleRate)` on start, or `.failure(Error)` if permission/device/AUHAL setup fails.
    func startInput(deviceID: AudioDeviceID) -> Result<Double, Error> {
        stopInput()
        guard let handle = engineHandle else {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: -1,
                userInfo: [NSLocalizedDescriptionKey: "DSP engine handle not initialized"]
            ))
        }

        // Reject early if macOS microphone permission was explicitly denied/restricted.
        let authStatus = AVCaptureDevice.authorizationStatus(for: .audio)
        if authStatus == .denied || authStatus == .restricted {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: -10,
                userInfo: [NSLocalizedDescriptionKey: "Microphone access denied in System Settings → Privacy & Security → Microphone"]
            ))
        }

        // Resolve target AudioDeviceID (falling back to macOS system default input when 0).
        let targetDeviceID: AudioDeviceID = (deviceID != 0) ? deviceID : Self.defaultInputDeviceID()
        guard targetDeviceID != 0 else {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: -2,
                userInfo: [NSLocalizedDescriptionKey: "No CoreAudio input device is currently available"]
            ))
        }

        // Step 1: Locate and instantiate the Apple AUHAL AudioComponentInstance.
        var compDesc = AudioComponentDescription(
            componentType: kAudioUnitType_Output,
            componentSubType: kAudioUnitSubType_HALOutput,
            componentManufacturer: kAudioUnitManufacturer_Apple,
            componentFlags: 0,
            componentFlagsMask: 0
        )
        guard let comp = AudioComponentFindNext(nil, &compDesc) else {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: -3,
                userInfo: [NSLocalizedDescriptionKey: "Unable to locate CoreAudio kAudioUnitSubType_HALOutput component"]
            ))
        }

        var maybeUnit: AudioComponentInstance?
        var status = AudioComponentInstanceNew(comp, &maybeUnit)
        guard status == noErr, let unit = maybeUnit else {
            return .failure(Self.makeCoreAudioError("AudioComponentInstanceNew(AUHAL) failed", status: status))
        }

        var shouldDisposeOnExit = true
        defer {
            if shouldDisposeOnExit {
                _ = AudioComponentInstanceDispose(unit)
            }
        }

        // Step 2: Enable input on Bus 1 (kAudioUnitScope_Input, element 1) and disable output on Bus 0 (kAudioUnitScope_Output, element 0).
        var enableInput: UInt32 = 1
        status = AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_EnableIO,
            kAudioUnitScope_Input,
            1,
            &enableInput,
            UInt32(MemoryLayout<UInt32>.size)
        )
        guard status == noErr else {
            return .failure(Self.makeCoreAudioError("Failed to enable AUHAL input on Bus 1", status: status))
        }

        var disableOutput: UInt32 = 0
        status = AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_EnableIO,
            kAudioUnitScope_Output,
            0,
            &disableOutput,
            UInt32(MemoryLayout<UInt32>.size)
        )
        guard status == noErr else {
            return .failure(Self.makeCoreAudioError("Failed to disable AUHAL output on Bus 0", status: status))
        }

        // Step 3: Bind the target CoreAudio AudioDeviceID onto the AUHAL.
        var devID = targetDeviceID
        status = AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_CurrentDevice,
            kAudioUnitScope_Global,
            0,
            &devID,
            UInt32(MemoryLayout<AudioDeviceID>.size)
        )
        guard status == noErr else {
            return .failure(Self.makeCoreAudioError("Failed to set AUHAL CurrentDevice \(targetDeviceID)", status: status))
        }

        // Step 4: Read native hardware stream format on Bus 1 Input scope (mSampleRate & mChannelsPerFrame).
        var hwFormat = AudioStreamBasicDescription()
        var asbdSize = UInt32(MemoryLayout<AudioStreamBasicDescription>.size)
        status = AudioUnitGetProperty(
            unit,
            kAudioUnitProperty_StreamFormat,
            kAudioUnitScope_Input,
            1,
            &hwFormat,
            &asbdSize
        )
        guard status == noErr, hwFormat.mSampleRate > 0, hwFormat.mChannelsPerFrame > 0 else {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: status == noErr ? -4 : Int(status),
                userInfo: [NSLocalizedDescriptionKey: String(
                    format: "AUHAL input device %u reported invalid format (%.0f Hz, %u ch, OSStatus=%d)",
                    targetDeviceID, hwFormat.mSampleRate, hwFormat.mChannelsPerFrame, status
                )]
            ))
        }

        // Step 5: Configure 32-bit Float PCM on Bus 1 Output scope matching exact hardware sample rate & channel count.
        let sampleRate = hwFormat.mSampleRate
        let chCount = hwFormat.mChannelsPerFrame
        let bytesPerSample = UInt32(MemoryLayout<Float>.size)
        var clientFormat = AudioStreamBasicDescription(
            mSampleRate: sampleRate,
            mFormatID: kAudioFormatLinearPCM,
            mFormatFlags: kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
            mBytesPerPacket: bytesPerSample * chCount,
            mFramesPerPacket: 1,
            mBytesPerFrame: bytesPerSample * chCount,
            mChannelsPerFrame: chCount,
            mBitsPerChannel: 32,
            mReserved: 0
        )
        status = AudioUnitSetProperty(
            unit,
            kAudioUnitProperty_StreamFormat,
            kAudioUnitScope_Output,
            1,
            &clientFormat,
            UInt32(MemoryLayout<AudioStreamBasicDescription>.size)
        )
        guard status == noErr else {
            return .failure(Self.makeCoreAudioError("Failed to set AUHAL 32-bit Float PCM client format", status: status))
        }

        // Query AUHAL maximum frames per slice so pre-allocated scratch buffers cover all driver buffer sizes.
        var maxFrames: UInt32 = 4096
        var maxFramesSize = UInt32(MemoryLayout<UInt32>.size)
        _ = AudioUnitGetProperty(
            unit,
            kAudioUnitProperty_MaximumFramesPerSlice,
            kAudioUnitScope_Global,
            0,
            &maxFrames,
            &maxFramesSize
        )

        // Update C++ DSP engine with the exact hardware sample rate before starting capture callbacks.
        kilocw_set_sample_rate(handle, Int32(sampleRate.rounded()))

        // Step 6: Allocate real-time callback context and register kAudioOutputUnitProperty_SetInputCallback.
        let ctx = AUHALInputContext(
            audioUnit: unit,
            engineHandle: handle,
            sampleRate: sampleRate,
            channelCount: chCount,
            initialFrames: Int(max(maxFrames, 4096))
        )
        let refCon = Unmanaged.passRetained(ctx).toOpaque()

        var callbackStruct = AURenderCallbackStruct(
            inputProc: Self.auhalInputCallback,
            inputProcRefCon: refCon
        )
        status = AudioUnitSetProperty(
            unit,
            kAudioOutputUnitProperty_SetInputCallback,
            kAudioUnitScope_Global,
            0,
            &callbackStruct,
            UInt32(MemoryLayout<AURenderCallbackStruct>.size)
        )
        guard status == noErr else {
            Unmanaged<AUHALInputContext>.fromOpaque(refCon).release()
            return .failure(Self.makeCoreAudioError("Failed to register AUHAL input callback", status: status))
        }

        // Step 7: Initialize and start the standalone AUHAL input unit.
        status = AudioUnitInitialize(unit)
        guard status == noErr else {
            var emptyCb = AURenderCallbackStruct(inputProc: nil, inputProcRefCon: nil)
            _ = AudioUnitSetProperty(unit, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 0, &emptyCb, UInt32(MemoryLayout<AURenderCallbackStruct>.size))
            Unmanaged<AUHALInputContext>.fromOpaque(refCon).release()
            return .failure(Self.makeCoreAudioError("AudioUnitInitialize(AUHAL) failed", status: status))
        }

        status = AudioOutputUnitStart(unit)
        guard status == noErr else {
            _ = AudioUnitUninitialize(unit)
            var emptyCb = AURenderCallbackStruct(inputProc: nil, inputProcRefCon: nil)
            _ = AudioUnitSetProperty(unit, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 0, &emptyCb, UInt32(MemoryLayout<AURenderCallbackStruct>.size))
            Unmanaged<AUHALInputContext>.fromOpaque(refCon).release()
            return .failure(Self.makeCoreAudioError("AudioOutputUnitStart(AUHAL) failed", status: status))
        }

        shouldDisposeOnExit = false
        inputAudioUnit = unit
        inputContextRef = refCon
        inputRunning = true
        return .success(sampleRate)
    }

    /// @brief Cleanly stops, uninitializes, and disposes the standalone CoreAudio `AUHAL` input unit
    ///        before releasing its callback context buffers.
    func stopInput() {
        if let unit = inputAudioUnit {
            _ = AudioOutputUnitStop(unit)
            _ = AudioUnitUninitialize(unit)
            var emptyCb = AURenderCallbackStruct(inputProc: nil, inputProcRefCon: nil)
            _ = AudioUnitSetProperty(
                unit,
                kAudioOutputUnitProperty_SetInputCallback,
                kAudioUnitScope_Global,
                0,
                &emptyCb,
                UInt32(MemoryLayout<AURenderCallbackStruct>.size)
            )
            _ = AudioComponentInstanceDispose(unit)
            inputAudioUnit = nil
        }
        if let ref = inputContextRef {
            Unmanaged<AUHALInputContext>.fromOpaque(ref).release()
            inputContextRef = nil
        }
        inputRunning = false
    }

    /// @brief Stops all CoreAudio property listeners and both input/output audio engines on deallocation.
    deinit {
        stopDeviceChangeMonitoring()
        stopInput()
        stopOutput()
    }
}
