//---------------------------------------------
// @file: platform/macos/Sources/CoreAudioManager.swift
// @author: John Durham (KD8UFZ)
// @date: 2026-12-17
// @description: CoreAudio input/output enumeration, 5-tier source classification, hot-plug listeners, AUHAL RX capture, and tear-down output AVAudioEngine rendering.
// @andMore: Defaults Monitor Output to built-in speakers over External Headphones when a TRRS splitter is attached.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------

import AVFoundation
import AudioToolbox
import CoreAudio
import Foundation

/// @brief 5-tier audio input classification used for automatic routing priority and UI badges.
enum AudioSourceClass: Int, Hashable {
    /// @brief Fallback for unrecognized virtual or aggregate devices.
    case unknown = 0
    /// @brief Priority 4/5: Built-in 3.5mm TRRS Line-In or internal Mac microphone.
    case builtInTrrs = 1
    /// @brief Priority 3: Generic USB audio device.
    case usbRigAudio = 2
    /// @brief Priority 1: KiloCW USB Keyer Hub (integrated TRS-USB audio).
    case kiloCwHardware = 3
    /// @brief Priority 2: Supported third-party radio/keyer interface (Digirig, Signalink, WinKeyer, Rig CODEC).
    case thirdPartyRadio = 4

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
    /// @brief Classified source tier.
    let sourceClass: AudioSourceClass
    /// @brief `true` for Priority 4 (3.5mm external mic / line-in jack).
    let isExternalLineIn: Bool
    /// @brief `true` for Priority 5 (Mac internal mic, where speaker monitor defaults OFF).
    let isInternalLaptopMic: Bool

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

/// @brief Descriptor for an available macOS CoreAudio output device used by the Monitor Output selector.
struct AudioOutputDevice: Identifiable, Hashable {
    let deviceID: AudioDeviceID
    let uid: String
    let name: String
    let sampleRate: Double
    let isBuiltInSpeakers: Bool
    let isExternalHeadphones: Bool
    var id: AudioDeviceID { deviceID }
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

    /// @brief Grows scratch buffers if a driver delivers more frames than the initial allocation.
    /// @param frames Frame count requested by `AURenderCallback`.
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

/// @brief CoreAudio manager for device enumeration, hot-plug listeners, standalone `AUHAL` RX capture,
///        and output-only `AVAudioEngine` TX sidetone / speaker monitor rendering.
final class CoreAudioManager {
    // MARK: - Audio Pipelines (Output-Only AVAudioEngine + Standalone AUHAL Input)

    /// @brief Output-only `AVAudioEngine` created on demand and torn down completely when `Mon` is OFF and TX/Test are idle.
    private var outputEngine: AVAudioEngine?
    /// @brief Pull-mode render node invoking `kilocw_render_tx_audio` on the CoreAudio IO thread.
    private var sourceNode: AVAudioSourceNode?
    /// @brief Active CoreAudio output `AudioDeviceID` bound to `outputEngine`.
    private var activeOutputDeviceID: AudioDeviceID = 0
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

    private static let fourCCInternalMic: UInt32 = 0x696D6963  // 'imic'
    private static let fourCCExternalMic: UInt32 = 0x656D6963  // 'emic'
    private static let fourCCLineIn: UInt32 = 0x6C696E65       // 'line'

    // MARK: - Engine Attachment & Hot-Plug Listeners

    /// @brief Binds the C++ `libkilocw_core` engine pointer used by real-time audio callbacks.
    /// @param engineHandle Valid opaque pointer returned by `kilocw_create`.
    func attach(engineHandle: OpaquePointer) {
        self.engineHandle = engineHandle
    }

    /// @brief Registers CoreAudio listeners for USB plug/unplug, default input switches, and 3.5mm jack changes.
    /// @param onChange Main-queue callback fired when device topology or jack state changes.
    func startDeviceChangeMonitoring(onChange: @escaping () -> Void) {
        stopDeviceChangeMonitoring()

        let devicesBlock: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
            DispatchQueue.main.async {
                // Rebind built-in data source listeners in case device IDs changed.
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

        rebindBuiltInDataSourceListeners(onChange: onChange)
    }

    /// @brief Re-attaches `kAudioDevicePropertyDataSource` listeners on built-in input devices.
    /// @param onChange Main-queue callback invoked when a built-in jack switches between `'imic'` and `'emic'`/`'line'`.
    private func rebindBuiltInDataSourceListeners(onChange: @escaping () -> Void) {
        var dsAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDataSource,
            mScope: kAudioDevicePropertyScopeInput,
            mElement: kAudioObjectPropertyElementMain
        )
        for (devID, block) in dataSourceListeners {
            _ = AudioObjectRemovePropertyListenerBlock(devID, &dsAddr, DispatchQueue.main, block)
        }
        dataSourceListeners.removeAll()

        // Watch built-in inputs so 3.5mm TRRS jack insertion/removal triggers an immediate update.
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

            // Variable-length AudioBufferList requires a raw allocation matching streamSize.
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

            let rawName = getStringProperty(deviceID: devID, selector: kAudioObjectPropertyName) ?? "Audio Input \(devID)"
            let uid = getStringProperty(deviceID: devID, selector: kAudioDevicePropertyDeviceUID) ?? "\(devID)"
            let sr = getNominalSampleRate(deviceID: devID) ?? 48000.0
            let transport = getTransportType(deviceID: devID)
            let dataSource = getInputDataSource(deviceID: devID)
            let sourceClass = classifySource(name: rawName, uid: uid, transport: transport)

            // Distinguish P4 (3.5mm external line-in / headset jack) from P5 (internal laptop mic).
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

            // Tag Intel Mac built-in inputs when their data source switches to the 3.5mm jack.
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

        // P1: KiloCW USB Keyer Hub (VID 0x1209 / PID 0x4B43).
        if lowerName.contains("kilocw") || lowerUid.contains("kilocw") ||
            lowerName.contains("kd8ufz") ||
            (lowerUid.contains("1209") && lowerUid.contains("4b43")) {
            return .kiloCwHardware
        }

        // P2: 3rd-party radio/keyer interfaces.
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

        // P3: Generic USB audio.
        if transport == kAudioDeviceTransportTypeUSB || lowerName.contains("usb") {
            return .usbRigAudio
        }

        // P4/P5: Built-in 3.5mm TRRS or internal mic.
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

    /// @brief Queries macOS for the current system default output `AudioDeviceID`.
    static func defaultOutputDeviceID() -> AudioDeviceID {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDefaultOutputDevice,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        var devID: AudioDeviceID = 0
        var size = UInt32(MemoryLayout<AudioDeviceID>.size)
        _ = AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &size, &devID)
        return devID
    }

    /// @brief Returns total output channels reported by `kAudioDevicePropertyStreamConfiguration` on output scope.
    private static func outputChannelCount(deviceID: AudioDeviceID) -> Int {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyStreamConfiguration,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        var propSize: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(deviceID, &addr, 0, nil, &propSize) == noErr,
              propSize > 0 else {
            return 0
        }
        let rawPtr = UnsafeMutableRawPointer.allocate(byteCount: Int(propSize), alignment: MemoryLayout<AudioBufferList>.alignment)
        defer { rawPtr.deallocate() }
        guard AudioObjectGetPropertyData(deviceID, &addr, 0, nil, &propSize, rawPtr) == noErr else {
            return 0
        }
        let abl = UnsafeMutableAudioBufferListPointer(rawPtr.assumingMemoryBound(to: AudioBufferList.self))
        return abl.reduce(0) { $0 + Int($1.mNumberChannels) }
    }

    /// @brief Reads `kAudioDevicePropertyDataSource` on the output scope (e.g., `'ispk'` vs `'hdpn'`).
    private static func getOutputDataSource(deviceID: AudioDeviceID) -> UInt32 {
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDataSource,
            mScope: kAudioDevicePropertyScopeOutput,
            mElement: kAudioObjectPropertyElementMain
        )
        guard AudioObjectHasProperty(deviceID, &addr) else { return 0 }
        var source: UInt32 = 0
        var size = UInt32(MemoryLayout<UInt32>.size)
        _ = AudioObjectGetPropertyData(deviceID, &addr, 0, nil, &size, &source)
        return source
    }

    /// @brief Enumerates all macOS CoreAudio output devices, putting built-in speakers first.
    static func listOutputDevices() -> [AudioOutputDevice] {
        var propSize: UInt32 = 0
        var addr = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyDevices,
            mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain
        )
        guard AudioObjectGetPropertyDataSize(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &propSize) == noErr,
              propSize > 0 else {
            return []
        }
        let count = Int(propSize) / MemoryLayout<AudioDeviceID>.size
        var ids = [AudioDeviceID](repeating: 0, count: count)
        guard AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &addr, 0, nil, &propSize, &ids) == noErr else {
            return []
        }

        let fourCCInternalSpeaker: UInt32 = 0x6973706B  // 'ispk'
        let fourCCHeadphones: UInt32      = 0x6864706E  // 'hdpn'

        var results: [AudioOutputDevice] = []
        for id in ids {
            guard outputChannelCount(deviceID: id) > 0 else { continue }
            let rawName = getStringProperty(deviceID: id, selector: kAudioObjectPropertyName) ?? "Output \(id)"
            let uid = getStringProperty(deviceID: id, selector: kAudioDevicePropertyDeviceUID) ?? "\(id)"
            let sr = getNominalSampleRate(deviceID: id) ?? 48000.0
            let transport = getTransportType(deviceID: id)
            let outSource = getOutputDataSource(deviceID: id)
            let lower = rawName.lowercased()

            let isHeadphones = (outSource == fourCCHeadphones) || lower.contains("headphone") || lower.contains("headset")
            let isBuiltInSpeakers = !isHeadphones && (
                (transport == kAudioDeviceTransportTypeBuiltIn && (outSource == fourCCInternalSpeaker || lower.contains("speaker") || lower.contains("built-in"))) ||
                lower.contains("macbook") || lower.contains("imac speakers") || lower.contains("mac mini speakers") || lower.contains("mac studio speakers")
            )

            results.append(AudioOutputDevice(
                deviceID: id,
                uid: uid,
                name: rawName,
                sampleRate: sr,
                isBuiltInSpeakers: isBuiltInSpeakers,
                isExternalHeadphones: isHeadphones
            ))
        }

        // Order built-in speakers first so TRRS headphone splitters do not hijack default monitor playback.
        return results.sorted { lhs, rhs in
            if lhs.isBuiltInSpeakers != rhs.isBuiltInSpeakers { return lhs.isBuiltInSpeakers }
            if lhs.isExternalHeadphones != rhs.isExternalHeadphones { return !lhs.isExternalHeadphones }
            return lhs.name.localizedCaseInsensitiveCompare(rhs.name) == .orderedAscending
        }
    }

    /// @brief Picks the preferred Monitor Output device (Built-in Speakers > non-headphone system default > first device).
    static func preferredMonitorOutputDevice(from devices: [AudioOutputDevice]) -> AudioOutputDevice? {
        if let speakers = devices.first(where: { $0.isBuiltInSpeakers }) {
            return speakers
        }
        let sysDefault = defaultOutputDeviceID()
        if let def = devices.first(where: { $0.deviceID == sysDefault && !$0.isExternalHeadphones }) {
            return def
        }
        return devices.first(where: { $0.deviceID == sysDefault }) ?? devices.first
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

    /// @brief Reads a `CFString` property from a CoreAudio device and bridges it to `String`.
    /// @param deviceID Target CoreAudio device ID.
    /// @param selector Property selector (e.g. `kAudioObjectPropertyName` or `kAudioDevicePropertyDeviceUID`).
    /// @return Bridged `String`, or `nil` on error.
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

    /// @brief Starts an output-only `AVAudioEngine` bound to `deviceID` (preferring built-in speakers when `0`).
    /// @param deviceID Target CoreAudio output `AudioDeviceID`, or `0` to pick built-in speakers / default output.
    /// @return `true` if output audio started cleanly; `false` on initialization failure.
    func startOutput(deviceID: AudioDeviceID = 0) -> Bool {
        let targetOutID: AudioDeviceID = (deviceID != 0)
            ? deviceID
            : (Self.preferredMonitorOutputDevice(from: Self.listOutputDevices())?.deviceID ?? Self.defaultOutputDeviceID())

        if outputRunning && activeOutputDeviceID == targetOutID {
            return true
        }
        stopOutput()
        guard let handle = engineHandle else { return false }

        var objcError: NSError?
        var started = false
        let noObjCException = KiloCWTryCatchObjC({
            let engine = AVAudioEngine()
            // Bind output AudioUnit to the selected CoreAudio output device BEFORE querying output format.
            if targetOutID != 0, let outUnit = engine.outputNode.audioUnit {
                var devID = targetOutID
                _ = AudioUnitSetProperty(
                    outUnit,
                    kAudioOutputUnitProperty_CurrentDevice,
                    kAudioUnitScope_Global,
                    0,
                    &devID,
                    UInt32(MemoryLayout<AudioDeviceID>.size)
                )
            }

            let mainMixer = engine.mainMixerNode
            let outFormat = engine.outputNode.outputFormat(forBus: 0)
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

            engine.attach(node)
            engine.connect(node, to: mainMixer, format: monoFormat)
            engine.prepare()

            do {
                try engine.start()
                self.outputEngine = engine
                self.sourceNode = node
                self.activeOutputDeviceID = targetOutID
                self.outputRunning = true
                started = true
            } catch {
                engine.stop()
                engine.reset()
                self.outputEngine = nil
                self.sourceNode = nil
                self.outputRunning = false
                started = false
            }
        }, &objcError)

        if !noObjCException {
            NSLog("KiloCW CoreAudio Output ObjC exception: %@", objcError?.localizedDescription ?? "unknown")
            outputEngine = nil
            sourceNode = nil
            outputRunning = false
            return false
        }
        return started
    }

    /// @brief Tears down `outputEngine` completely, releasing the `AVAudioSourceNode` and CoreAudio IO proc.
    func stopOutput() {
        guard outputEngine != nil || outputRunning else { return }
        _ = KiloCWTryCatchObjC({
            if let engine = self.outputEngine {
                engine.stop()
                if let node = self.sourceNode {
                    engine.detach(node)
                }
                engine.reset()
            }
        }, nil)
        sourceNode = nil
        outputEngine = nil
        activeOutputDeviceID = 0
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

        // Bus 1 is the AUHAL input element.
        let status = AudioUnitRender(
            ctx.audioUnit,
            ioActionFlags,
            inTimeStamp,
            1,
            inNumberFrames,
            &bufferList
        )
        guard status == noErr else { return status }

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

        let authStatus = AVCaptureDevice.authorizationStatus(for: .audio)
        if authStatus == .denied || authStatus == .restricted {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: -10,
                userInfo: [NSLocalizedDescriptionKey: "Microphone access denied in System Settings → Privacy & Security → Microphone"]
            ))
        }

        let targetDeviceID: AudioDeviceID = (deviceID != 0) ? deviceID : Self.defaultInputDeviceID()
        guard targetDeviceID != 0 else {
            return .failure(NSError(
                domain: "org.kilocw.CoreAudio",
                code: -2,
                userInfo: [NSLocalizedDescriptionKey: "No CoreAudio input device is currently available"]
            ))
        }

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

        // AUHAL requires enabling input on Bus 1 and explicitly disabling output on Bus 0.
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

        // Client format goes on Bus 1 Output scope and must match hardware rate and channel count.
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

        // Sync the DSP sample rate before AUHAL callbacks start firing.
        kilocw_set_sample_rate(handle, Int32(sampleRate.rounded()))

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

    /// @brief Stops, uninitializes, and disposes the AUHAL input unit, then frees its callback context.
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
