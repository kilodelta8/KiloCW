// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 John Durham (KD8UFZ)

import AVFoundation
import AudioToolbox
import CoreAudio
import Foundation

struct AudioInputDevice: Identifiable, Hashable {
    let deviceID: AudioDeviceID
    let uid: String
    let name: String
    let sampleRate: Double
    var id: AudioDeviceID { deviceID }
}

/// Native macOS CoreAudio manager:
/// - Enumerates CoreAudio input devices via AudioObjectGetPropertyData
/// - Runs low-latency AVAudioEngine input tap feeding C++ RxPipeline
/// - Runs real-time AVAudioSourceNode for zero-click raised-cosine TX sidetone
///   (and clocks the built-in Test Signal generator cleanly offline)
final class CoreAudioManager {
    private let outputEngine = AVAudioEngine()
    private var sourceNode: AVAudioSourceNode?
    private var outputRunning = false

    private let inputEngine = AVAudioEngine()
    private var inputRunning = false

    private var engineHandle: OpaquePointer?

    func attach(engineHandle: OpaquePointer) {
        self.engineHandle = engineHandle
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
            // Check input stream channel count > 0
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

            let name = getStringProperty(deviceID: devID, selector: kAudioObjectPropertyName) ?? "Audio Input \(devID)"
            let uid = getStringProperty(deviceID: devID, selector: kAudioDevicePropertyDeviceUID) ?? "\(devID)"
            let sr = getNominalSampleRate(deviceID: devID) ?? 48000.0
            results.append(AudioInputDevice(deviceID: devID, uid: uid, name: name, sampleRate: sr))
        }
        return results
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

    /// Starts the real-time TX sidetone output node (outputs silence when idle).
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

    /// Starts live CoreAudio capture on the specified AudioDeviceID.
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
                // Fall back to default device if specific device bind fails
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

        inputNode.installTap(onBus: 0, bufferSize: 512, format: tapFormat) { buffer, _ in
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
        stopInput()
        stopOutput()
    }
}
