import Foundation
import CoreBluetooth
import Combine

final class BLEManager: NSObject, ObservableObject {
    static let serviceUUID     = CBUUID(string: "A0B1C2D3-E4F5-4A5B-8C9D-0E1F2A3B4C5D")
    static let realtimeChrUUID = CBUUID(string: "A0B1C2D3-E4F5-4A5B-8C9D-0E1F2A3B4C5E")
    static let geomChrUUID     = CBUUID(string: "A0B1C2D3-E4F5-4A5B-8C9D-0E1F2A3B4C5F")
    static let textChrUUID     = CBUUID(string: "A0B1C2D3-E4F5-4A5B-8C9D-0E1F2A3B4C60")
    static let batteryChrUUID  = CBUUID(string: "A0B1C2D3-E4F5-4A5B-8C9D-0E1F2A3B4C61")

    @Published var isConnected = false
    @Published var isReady = false
    @Published var statusText = "搜尋 MotoNav-S3 中..."
    @Published var espBatteryPercent: Int? = nil
    @Published var espBatteryCharging = false
    @Published var espBatteryMv: Int = 0
    @Published var espLeanDeg: Int = 0

    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var realtimeChr: CBCharacteristic?
    private var geomChr: CBCharacteristic?
    private var textChr: CBCharacteristic?
    private var batteryChr: CBCharacteristic?

    override init() {
        super.init()
        central = CBCentralManager(delegate: self, queue: nil)
    }

    func reconnect() {
        guard central.state == .poweredOn else { return }
        statusText = "搜尋 MotoNav-S3 中..."
        central.scanForPeripherals(withServices: [Self.serviceUUID], options: [
            CBCentralManagerScanOptionAllowDuplicatesKey: false
        ])
    }

    func sendRealtime(
        navActive: Bool,
        camAlert: Bool,
        turnIcon: UInt8,
        speedKmh: UInt8,
        distMeters: UInt16,
        etaMinutes: UInt16,
        headingDeg: Int16,
        camLimitKmh: UInt8,
        camDistM: UInt16,
        lanes: [UInt8],
        hour: UInt8,
        minute: UInt8
    ) {
        guard let p = peripheral, let chr = realtimeChr, isConnected else { return }

        var data = Data()
        data.append(0x4D) // magic 'M'
        var flags: UInt8 = 0
        if navActive { flags |= 0x01 }
        if camAlert  { flags |= 0x02 }
        data.append(flags)
        data.append(turnIcon)
        data.append(speedKmh)
        appendLE(&data, distMeters)
        appendLE(&data, etaMinutes)
        appendLE(&data, headingDeg)
        data.append(camLimitKmh)
        appendLE(&data, camDistM)

        let count = UInt8(min(lanes.count, 8))
        data.append(count)
        for i in 0..<8 {
            data.append(i < lanes.count ? lanes[i] : 0)
        }
        data.append(hour)
        data.append(minute)

        p.writeValue(data, for: chr, type: .withoutResponse)
    }

    @discardableResult
    func sendGeometry(points: [(Int16, Int16)], branchBearings: [Int16]) -> Bool {
        guard let p = peripheral, let chr = geomChr, isConnected else { return false }
        var data = Data()
        let ptCnt = min(points.count, 32)
        let brCnt = min(branchBearings.count, 6)
        data.append(UInt8(ptCnt))
        data.append(UInt8(brCnt))

        for i in 0..<32 {
            if i < ptCnt {
                appendLE(&data, points[i].0)
                appendLE(&data, points[i].1)
            } else {
                appendLE(&data, Int16(0))
                appendLE(&data, Int16(0))
            }
        }
        for i in 0..<6 {
            appendLE(&data, i < brCnt ? branchBearings[i] : Int16(0))
        }
        p.writeValue(data, for: chr, type: .withoutResponse)
        return true
    }

    @discardableResult
    func sendRoadName(_ name: String) -> Bool {
        guard let p = peripheral, let chr = textChr, isConnected else { return false }
        let clipped = String(name.prefix(28))
        guard let utf8 = clipped.data(using: .utf8) else { return false }
        p.writeValue(utf8, for: chr, type: .withoutResponse)
        return true
    }

    private func appendLE<T: FixedWidthInteger>(_ data: inout Data, _ value: T) {
        var le = value.littleEndian
        withUnsafeBytes(of: &le) { data.append(contentsOf: $0) }
    }
}

extension BLEManager: CBCentralManagerDelegate {
    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        if central.state == .poweredOn {
            reconnect()
        } else {
            isConnected = false
            isReady = false
            statusText = "藍牙未開啟"
        }
    }

    func centralManager(_ central: CBCentralManager,
                        didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any],
                        rssi RSSI: NSNumber) {
        self.peripheral = peripheral
        self.peripheral?.delegate = self
        statusText = "連線至 \(peripheral.name ?? "MotoNav-S3") 中..."
        central.stopScan()
        central.connect(peripheral, options: nil)
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        isConnected = true
        isReady = false
        statusText = "已連線 MotoNav-S3"
        peripheral.discoverServices([Self.serviceUUID])
    }

    func centralManager(_ central: CBCentralManager,
                        didDisconnectPeripheral peripheral: CBPeripheral,
                        error: Error?) {
        isConnected = false
        isReady = false
        realtimeChr = nil
        geomChr = nil
        textChr = nil
        batteryChr = nil
        statusText = "藍牙已斷開，重連中..."
        reconnect()
    }
}

extension BLEManager: CBPeripheralDelegate {
    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard let svcs = peripheral.services else { return }
        for svc in svcs where svc.uuid == Self.serviceUUID {
            peripheral.discoverCharacteristics([
                Self.realtimeChrUUID,
                Self.geomChrUUID,
                Self.textChrUUID,
                Self.batteryChrUUID
            ], for: svc)
        }
    }

    func peripheral(_ peripheral: CBPeripheral,
                    didDiscoverCharacteristicsFor service: CBService,
                    error: Error?) {
        guard let chrs = service.characteristics else { return }
        for chr in chrs {
            switch chr.uuid {
            case Self.realtimeChrUUID: realtimeChr = chr
            case Self.geomChrUUID:     geomChr = chr
            case Self.textChrUUID:     textChr = chr
            case Self.batteryChrUUID:
                batteryChr = chr
                peripheral.setNotifyValue(true, for: chr)
                peripheral.readValue(for: chr)
            default: break
            }
        }
        if realtimeChr != nil && geomChr != nil && textChr != nil {
            DispatchQueue.main.async {
                self.isReady = true
            }
        }
    }

    func peripheral(_ peripheral: CBPeripheral,
                    didUpdateValueFor characteristic: CBCharacteristic,
                    error: Error?) {
        guard characteristic.uuid == Self.batteryChrUUID,
              let data = characteristic.value,
              data.count >= 5 else { return }

        let pct = Int(data[0])
        let mv = Int(UInt16(data[1]) | (UInt16(data[2]) << 8))
        let flags = data[3]
        let lean = Int(Int8(bitPattern: data[4]))

        DispatchQueue.main.async {
            self.espBatteryPercent = (flags & 0x04) != 0 ? pct : nil
            self.espBatteryCharging = (flags & 0x01) != 0
            self.espBatteryMv = mv
            self.espLeanDeg = lean
        }
    }
}
