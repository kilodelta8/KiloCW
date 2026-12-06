// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AVFoundation
import AudioToolbox
import CoreAudio
import Foundation

enum AudioSourceClass: Int, Hashable {
    case unknown = 0
    case builtInTrrs = 1      // Priority 4/5: Built-in 3.5mm TRRS Line-In or Internal Mic
    case usbRigAudio = 2      // Priority 3: Generic USB Audio Device
    case kiloCwHardware = 3   // Priority 1: Proprietary KiloCW USB Keyer Hub
    case thirdPartyRadio = 4  // Priority 2: Supported 3rd-Party Keyer / Radio Interface (Digirig, Signalink, WinKeyer)

    var shortBadge: String {
        switch self {
        case .kiloCwHardware: return "P1 • KILOCW HUB"
        case .thirdPartyRadio: return "P2 • RIG INTERFACE"
        case .usbRigAudio: return "P3 • USB AUDIO"
        case .builtInTrrs: return "P4 • 3.5mm TRRS"
        case .unknown: return "AUDIO INPUT"
        }
    }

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

struct AudioInputDevice: Identifiable, Hashable {
    let deviceID: AudioDeviceID
    let uid: String
    let name: String
    let sampleRate: Double
    let sourceClass: AudioSourceClass
    let isExternalLineIn: Bool     // Priority 4: 3.5mm external mic / line-in jack
    let isInternalLaptopMic: Bool  // Priority 5: Mac's built-in internal microphone (monitor defaults OFF)

    var id: AudioDeviceID { deviceID }

    var priorityRank: Int {
        switch sourceClass {
        case .kiloCwHardware: return 1
        case .thirdPartyRadio: return 2
        case .usbRigAudio: return 3
        case .builtInTrrs: return isExternalLineIn ? 4 : 5
        case .unknown: return 6
        }
    }

    /// Concise badge reflecting exact 5-tier audio routing priority.
    var activeBadgeLabel: String {
        if sourceClass == .builtInTrrs {
            return isExternalLineIn ? "P4 • 3.5mm LINE-IN" : "P5 • BUILT-IN MIC"
        }
        return sourceClass.shortBadge
    }
}

/// Native macOS CoreAudio manager with:
/// - Full CoreAudio input enumeration (built-in mic, 3.5mm external line-in, USB, KiloCW TRS-USB)
/// - Live hot-plug monitoring for USB devices, default input switches, and 3.5mm TRRS jack insertion
/// - Low-latency AVAudioEngine input capture + AVAudioSourceNode sidetone & live speaker pass-through
final class CoreAudioManager {
    private let outputEngine = AVAudioEngine()
    private var sourceNode: AVAudioSourceNode?
    private var outputRunning = false

    private let inputEngine = AVAudioEngine()
    private var inputRunning = false

    private var engineHandle: OpaquePointer?
    private var deviceListListener: AudioObjectPropertyListenerBlock?
    private var defaultInputListener: AudioObjectPropertyListenerBlock?
    private var dataSourceListeners: [(AudioDeviceID, AudioObjectPropertyListenerBlock)] = []

    // FourCC data source codes on macOS CoreAudio built-in inputs
    private static let fourCCInternalMic: UInt32 = 0x696D6963  // 'imic'
    private static let fourCCExternalMic: UInt32 = 0x656D6963  // 'emic'
    private static let fourCCLineIn: UInt32 = 0x6C696E65       // 'line'

    func attach(engineHandle: OpaquePointer) {
        self.engineHandle = engineHandle
    }

    /// Registers CoreAudio listeners for USB plug/unplug, default input changes, and 3.5mm jack state changes.
    func startDeviceChangeMonitoring(onChange: @escaping () -> Void) {
        stopDeviceChangeMonitoring()

        let devicesBlock: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
            DispatchQueue.main.async {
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

    private func rebindBuiltInDataSourceListeners(onChange: @escaping () -> Void) {
        // Clear previous per-device data source listeners
        var dsAddr = AudioObjectPropertyAddress(
            mSelector: kAudioDevicePropertyDataSource,
            mScope: kAudioDevicePropertyScopeInput,
            mElement: kAudioObjectPropertyElementMain
        )
        for (devID, block) in dataSourceListeners {
            _ = AudioObjectRemovePropertyListenerBlock(devID, &dsAddr, DispatchQueue.main, block)
        }
        dataSourceListeners.removeAll()

        // Attach to built-in input devices so 3.5mm TRRS jack insertion/removal triggers instant update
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

            // Show clear label if Intel Mac switches the built-in device's data source to 3.5mm jack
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

    /// Selects the highest-priority input device automatically using the strict 5-tier priority chain:
    ///   1. Proprietary KiloCW USB Keyer Hub
    ///   2. Supported 3rd-Party Keyer / Radio Interface (Digirig, Signalink, WinKeyer, Rig USB CODEC)
    ///   3. Generic USB Audio Device
    ///   4. 3.5mm External Line-In / TRRS Headset Jack
    ///   5. Built-In Internal Microphone (final fallback)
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

    private static func classifySource(name: String, uid: String, transport: UInt32) -> AudioSourceClass {
        let lowerName = name.lowercased()
        let lowerUid = uid.lowercased()

        // Priority 1: Proprietary KiloCW USB Keyer Hub
        if lowerName.contains("kilocw") || lowerUid.contains("kilocw") ||
            lowerName.contains("kd8ufz") ||
            (lowerUid.contains("1209") && lowerUid.contains("4b43")) {
            return .kiloCwHardware
        }

        // Priority 2: Supported 3rd-Party Keyer / Radio Interfaces (Digirig, Signalink, WinKeyer, Rig CODECs)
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

        // Priority 3: Generic USB Audio Device
        if transport == kAudioDeviceTransportTypeUSB || lowerName.contains("usb") {
            return .usbRigAudio
        }

        // Priority 4/5: Built-in 3.5mm TRRS Line-In or Internal Microphone
        if transport == kAudioDeviceTransportTypeBuiltIn {
            return .builtInTrrs
        }

        return .unknown
    }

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

    func startOutput() -> Bool {
        if outputRunning { return true }
        guard let handle = engineHandle else { return false }

        let mainMixer = outputEngine.mainMixerNode
        let outFormat = outputEngine.outputNode.outputFormat(forBus: 0)
        let sr = outFormat.sampleRate > 0 ? outFormat.sampleRate : 48000.0
        guard let monoFormat = AVAudioFormat(
            commonFormat: .pcmFormatFloat32,
            sampleRate: sr,
            channels: 1,
            interleaved: false
        ) else {
            return false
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

        sourceNode = node
        outputEngine.attach(node)
        outputEngine.connect(node, to: mainMixer, format: monoFormat)

        do {
            try outputEngine.start()
            outputRunning = true
            return true
        } catch {
            outputRunning = false
            return false
        }
    }

    func stopOutput() {
        guard outputRunning else { return }
        outputEngine.stop()
        if let node = sourceNode {
            outputEngine.detach(node)
            sourceNode = nil
        }
        outputRunning = false
    }

    func startInput(deviceID: AudioDeviceID) -> Result<Double, Error> {
        stopInput()
        guard let handle = engineHandle else {
            return .failure(NSError(domain: "KiloCW", code: -1, userInfo: [NSLocalizedDescriptionKey: "Engine not initialized"]))
        }

        let inputNode = inputEngine.inputNode
        if deviceID != 0, let audioUnit = inputNode.audioUnit {
            var mutableID = deviceID
            let status = AudioUnitSetProperty(
                audioUnit,
                kAudioOutputUnitProperty_CurrentDevice,
                kAudioUnitScope_Global,
                0,
                &mutableID,
                UInt32(MemoryLayout<AudioDeviceID>.size)
            )
            if status != noErr {
                NSLog("KiloCW CoreAudio: Warning binding device %u (status=%d), using default.", deviceID, status)
            }
        }

        let hwFormat = inputNode.outputFormat(forBus: 0)
        let sr = hwFormat.sampleRate > 0 ? hwFormat.sampleRate : 48000.0
        kilocw_set_sample_rate(handle, Int32(sr))

        guard let tapFormat = AVAudioFormat(
            commonFormat: .pcmFormatFloat32,
            sampleRate: sr,
            channels: 1,
            interleaved: false
        ) else {
            return .failure(NSError(domain: "KiloCW", code: -2, userInfo: [NSLocalizedDescriptionKey: "Unable to create mono PCM format"]))
        }

        // Low-latency 256-sample (~5.3 ms at 48 kHz) input tap for crisp live speaker monitoring & DSP
        inputNode.installTap(onBus: 0, bufferSize: 256, format: tapFormat) { buffer, _ in
            guard let channelData = buffer.floatChannelData else { return }
            let count = Int(buffer.frameLength)
            if count > 0 {
                kilocw_process_rx_audio(handle, channelData[0], count)
            }
        }

        do {
            try inputEngine.start()
            inputRunning = true
            return .success(sr)
        } catch {
            inputNode.removeTap(onBus: 0)
            inputRunning = false
            return .failure(error)
        }
    }

    func stopInput() {
        guard inputRunning else { return }
        inputEngine.inputNode.removeTap(onBus: 0)
        inputEngine.stop()
        inputRunning = false
    }

    deinit {
        stopDeviceChangeMonitoring()
        stopInput()
        stopOutput()
    }
}
