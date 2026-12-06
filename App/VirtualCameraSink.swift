import Foundation
import CoreMediaIO
import CoreMedia
import CoreVideo

/// Connects to the StageCam camera extension's sink stream and pushes composited frames into it.
final class VirtualCameraSink {
    private let lock = NSLock()
    private var deviceID: CMIOObjectID = 0
    private var sinkStreamID: CMIOStreamID = 0
    private var queue: CMSimpleQueue?
    private var formatDescription: CMFormatDescription?

    var isConnected: Bool {
        lock.lock(); defer { lock.unlock() }
        return queue != nil
    }

    /// Looks for the StageCam device and starts its sink stream. Safe to call repeatedly.
    @discardableResult
    func connectIfAvailable() -> Bool {
        if isConnected { return true }
        guard let device = Self.findStageCamDevice() else { return false }
        let streams = Self.streamIDs(of: device)
        guard streams.count >= 2 else { return false }
        let sink = streams[1]   // The extension adds the source first and the sink second.

        var unmanagedQueue: Unmanaged<CMSimpleQueue>?
        let status = CMIOStreamCopyBufferQueue(sink, { _, _, _ in }, nil, &unmanagedQueue)
        guard status == noErr, let simpleQueue = unmanagedQueue?.takeUnretainedValue() else {
            NSLog("StageCam: CMIOStreamCopyBufferQueue failed (\(status))")
            return false
        }
        let startStatus = CMIODeviceStartStream(device, sink)
        guard startStatus == noErr else {
            NSLog("StageCam: CMIODeviceStartStream failed (\(startStatus))")
            return false
        }

        lock.lock()
        deviceID = device
        sinkStreamID = sink
        queue = simpleQueue
        lock.unlock()
        return true
    }

    func disconnect() {
        lock.lock(); defer { lock.unlock() }
        if queue != nil {
            CMIODeviceStopStream(deviceID, sinkStreamID)
        }
        queue = nil
    }

    /// Enqueues a frame. Drops it if the extension hasn't consumed the previous ones yet.
    func send(_ pixelBuffer: CVPixelBuffer) {
        lock.lock(); defer { lock.unlock() }
        guard let queue else { return }
        guard CMSimpleQueueGetCount(queue) < CMSimpleQueueGetCapacity(queue) else { return }

        if formatDescription == nil
            || !CMVideoFormatDescriptionMatchesImageBuffer(formatDescription!, imageBuffer: pixelBuffer) {
            var description: CMFormatDescription?
            CMVideoFormatDescriptionCreateForImageBuffer(allocator: kCFAllocatorDefault,
                                                         imageBuffer: pixelBuffer,
                                                         formatDescriptionOut: &description)
            formatDescription = description
        }
        guard let formatDescription else { return }

        var timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: StageCamConfig.frameRate),
                                        presentationTimeStamp: CMClockGetTime(CMClockGetHostTimeClock()),
                                        decodeTimeStamp: .invalid)
        var sampleBuffer: CMSampleBuffer?
        let status = CMSampleBufferCreateReadyWithImageBuffer(allocator: kCFAllocatorDefault,
                                                              imageBuffer: pixelBuffer,
                                                              formatDescription: formatDescription,
                                                              sampleTiming: &timing,
                                                              sampleBufferOut: &sampleBuffer)
        guard status == noErr, let sampleBuffer else { return }

        let element = Unmanaged.passRetained(sampleBuffer)
        if CMSimpleQueueEnqueue(queue, element: element.toOpaque()) != noErr {
            element.release()
        }
    }

    // MARK: CoreMediaIO lookups

    private static func address(_ selector: Int) -> CMIOObjectPropertyAddress {
        CMIOObjectPropertyAddress(mSelector: CMIOObjectPropertySelector(selector),
                                  mScope: CMIOObjectPropertyScope(kCMIOObjectPropertyScopeGlobal),
                                  mElement: CMIOObjectPropertyElement(kCMIOObjectPropertyElementMain))
    }

    private static func findStageCamDevice() -> CMIOObjectID? {
        var addr = address(Int(kCMIOHardwarePropertyDevices))
        var dataSize: UInt32 = 0
        var dataUsed: UInt32 = 0
        let system = CMIOObjectID(kCMIOObjectSystemObject)
        guard CMIOObjectGetPropertyDataSize(system, &addr, 0, nil, &dataSize) == noErr else { return nil }

        let count = Int(dataSize) / MemoryLayout<CMIOObjectID>.size
        var devices = [CMIOObjectID](repeating: 0, count: count)
        let status = devices.withUnsafeMutableBytes { raw in
            CMIOObjectGetPropertyData(system, &addr, 0, nil, dataSize, &dataUsed, raw.baseAddress)
        }
        guard status == noErr else { return nil }

        let wantedUID = StageCamConfig.deviceUUID.uuidString
        for device in devices {
            if stringProperty(of: device, selector: Int(kCMIODevicePropertyDeviceUID)) == wantedUID { return device }
        }
        for device in devices {
            if stringProperty(of: device, selector: Int(kCMIOObjectPropertyName)) == StageCamConfig.deviceName { return device }
        }
        return nil
    }

    private static func stringProperty(of object: CMIOObjectID, selector: Int) -> String? {
        var addr = address(selector)
        var value: Unmanaged<CFString>?
        var used: UInt32 = 0
        let status = CMIOObjectGetPropertyData(object, &addr, 0, nil,
                                               UInt32(MemoryLayout<Unmanaged<CFString>?>.size), &used, &value)
        guard status == noErr, let value else { return nil }
        return value.takeRetainedValue() as String
    }

    private static func streamIDs(of device: CMIOObjectID) -> [CMIOStreamID] {
        var addr = address(Int(kCMIODevicePropertyStreams))
        var dataSize: UInt32 = 0
        var dataUsed: UInt32 = 0
        guard CMIOObjectGetPropertyDataSize(device, &addr, 0, nil, &dataSize) == noErr else { return [] }
        let count = Int(dataSize) / MemoryLayout<CMIOStreamID>.size
        var ids = [CMIOStreamID](repeating: 0, count: count)
        let status = ids.withUnsafeMutableBytes { raw in
            CMIOObjectGetPropertyData(device, &addr, 0, nil, dataSize, &dataUsed, raw.baseAddress)
        }
        return status == noErr ? ids : []
    }
}
