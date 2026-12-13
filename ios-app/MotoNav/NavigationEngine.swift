import Foundation
import CoreLocation
import Combine

struct NavStepModel {
    let instruction: String
    let roadName: String
    let turnIcon: UInt8
    let maneuverCoord: CLLocationCoordinate2D
    let distanceMeters: Double
    let lanes: [UInt8]
    let branchBearings: [Int16]
}

final class NavigationEngine: NSObject, ObservableObject {
    @Published var isNavigating = false
    @Published var currentSpeedKmh = 0
    @Published var nextRoadName = "Ready"
    @Published var distanceToTurnM = 0
    @Published var currentTurnIcon: UInt8 = 0
    @Published var currentLanes: [UInt8] = []
    @Published var errorMessage: String?

    private let locationMgr = CLLocationManager()
    private var ble: BLEManager?
    private var steps: [NavStepModel] = []
    private var routeCoords: [CLLocationCoordinate2D] = []
    private var currentStepIdx = 0
    private var lastGeomSentAt = Date.distantPast
    private var lastRoadSent = ""

    override init() {
        super.init()
        locationMgr.delegate = self
        locationMgr.desiredAccuracy = kCLLocationAccuracyBestForNavigation
        locationMgr.distanceFilter = 3
        locationMgr.allowsBackgroundLocationUpdates = true
        locationMgr.pausesLocationUpdatesAutomatically = false
    }

    func bind(ble: BLEManager) {
        self.ble = ble
    }

    func requestLocationPermission() {
        locationMgr.requestAlwaysAuthorization()
        locationMgr.startUpdatingLocation()
    }

    func startNavigation(to destination: CLLocationCoordinate2D, mapboxToken: String) {
        let token = mapboxToken.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !token.isEmpty else {
            errorMessage = "Please enter your Mapbox Public Token first."
            return
        }
        guard let origin = locationMgr.location?.coordinate else {
            errorMessage = "Waiting for GPS lock..."
            locationMgr.requestLocation()
            return
        }

        errorMessage = nil
        let urlStr = "https://api.mapbox.com/directions/v5/mapbox/driving/\(origin.longitude),\(origin.latitude);\(destination.longitude),\(destination.latitude)?steps=true&geometries=geojson&overview=full&banner_instructions=true&access_token=\(token)"
        guard let url = URL(string: urlStr) else { return }

        URLSession.shared.dataTask(with: url) { [weak self] data, _, err in
            DispatchQueue.main.async {
                guard let self else { return }
                if let err {
                    self.errorMessage = err.localizedDescription
                    return
                }
                guard let data else { return }
                self.parseMapboxDirections(data: data)
            }
        }.resume()
    }

    func stopNavigation() {
        isNavigating = false
        steps = []
        routeCoords = []
        currentLanes = []
        nextRoadName = "Stopped"
        pushRealtimePacket(location: locationMgr.location)
    }

    private func parseMapboxDirections(data: Data) {
        guard let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let routes = json["routes"] as? [[String: Any]],
              let route = routes.first,
              let geom = route["geometry"] as? [String: Any],
              let coordsRaw = geom["coordinates"] as? [[Double]],
              let legs = route["legs"] as? [[String: Any]],
              let leg = legs.first,
              let rawSteps = leg["steps"] as? [[String: Any]] else {
            errorMessage = "Failed to parse Mapbox route response."
            return
        }

        routeCoords = coordsRaw.compactMap { pair in
            guard pair.count >= 2 else { return nil }
            return CLLocationCoordinate2D(latitude: pair[1], longitude: pair[0])
        }

        steps = rawSteps.map { step in
            let maneuver = step["maneuver"] as? [String: Any] ?? [:]
            let locArr = maneuver["location"] as? [Double] ?? [0, 0]
            let mType = maneuver["type"] as? String ?? "turn"
            let mMod = maneuver["modifier"] as? String ?? "straight"
            let inst = maneuver["instruction"] as? String ?? ""
            let name = (step["name"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "Road"
            let dist = step["distance"] as? Double ?? 0

            var encodedLanes: [UInt8] = []
            var bearings: [Int16] = []

            if let intersections = step["intersections"] as? [[String: Any]],
               let firstInter = intersections.first {
                if let bArr = firstInter["bearings"] as? [Int] {
                    bearings = bArr.prefix(6).map { Int16($0) }
                }
                if let lanesArr = firstInter["lanes"] as? [[String: Any]] {
                    for lane in lanesArr.prefix(8) {
                        let valid = lane["valid"] as? Bool ?? false
                        let inds = lane["indications"] as? [String] ?? []
                        encodedLanes.append(Self.encodeLane(valid: valid, indications: inds))
                    }
                }
            }

            return NavStepModel(
                instruction: inst,
                roadName: name,
                turnIcon: Self.mapTurnIcon(type: mType, modifier: mMod),
                maneuverCoord: CLLocationCoordinate2D(
                    latitude: locArr.count > 1 ? locArr[1] : 0,
                    longitude: locArr.first ?? 0
                ),
                distanceMeters: dist,
                lanes: encodedLanes,
                branchBearings: bearings
            )
        }

        currentStepIdx = min(1, max(0, steps.count - 1))
        isNavigating = !steps.isEmpty
        if isNavigating {
            updateForLocation(locationMgr.location)
        }
    }

    private func updateForLocation(_ location: CLLocation?) {
        guard let loc = location else { return }
        let spd = max(0, Int((loc.speed >= 0 ? loc.speed : 0) * 3.6))
        currentSpeedKmh = spd

        if isNavigating, !steps.isEmpty {
            if currentStepIdx < steps.count - 1 {
                let target = CLLocation(latitude: steps[currentStepIdx].maneuverCoord.latitude,
                                        longitude: steps[currentStepIdx].maneuverCoord.longitude)
                let dist = loc.distance(from: target)
                if dist < 22 {
                    currentStepIdx += 1
                }
            }

            let active = steps[currentStepIdx]
            let target = CLLocation(latitude: active.maneuverCoord.latitude,
                                    longitude: active.maneuverCoord.longitude)
            distanceToTurnM = max(0, Int(loc.distance(from: target)))
            currentTurnIcon = active.turnIcon
            currentLanes = active.lanes
            nextRoadName = active.roadName
        }

        pushRealtimePacket(location: loc)
    }

    private func pushRealtimePacket(location: CLLocation?) {
        guard let ble, ble.isConnected else { return }

        let now = Date()
        let cal = Calendar.current
        let hour = UInt8(cal.component(.hour, from: now))
        let minute = UInt8(cal.component(.minute, from: now))

        let course = (location?.course ?? -1) >= 0 ? location!.course : 0
        ble.sendRealtime(
            navActive: isNavigating,
            camAlert: false,
            turnIcon: currentTurnIcon,
            speedKmh: UInt8(min(255, currentSpeedKmh)),
            distMeters: UInt16(min(65535, distanceToTurnM)),
            etaMinutes: UInt16(steps.count * 2),
            headingDeg: Int16(course),
            camLimitKmh: 0,
            camDistM: 0,
            lanes: currentLanes,
            hour: hour,
            minute: minute
        )

        if nextRoadName != lastRoadSent {
            lastRoadSent = nextRoadName
            ble.sendRoadName(nextRoadName)
        }

        if let loc = location, now.timeIntervalSince(lastGeomSentAt) >= 1.5 {
            lastGeomSentAt = now
            let pts = computeHeadingUpPoints(origin: loc.coordinate, headingDeg: course)
            let branches = (currentStepIdx < steps.count) ? steps[currentStepIdx].branchBearings.map {
                Int16(((Int($0) - Int(course)) + 540) % 360 - 180)
            } : []
            ble.sendGeometry(points: pts, branchBearings: branches)
        }
    }

    private func computeHeadingUpPoints(origin: CLLocationCoordinate2D, headingDeg: Double) -> [(Int16, Int16)] {
        guard !routeCoords.isEmpty else { return [] }
        let latRad = origin.latitude * .pi / 180.0
        let mPerDegLat = 111132.0
        let mPerDegLon = 111320.0 * cos(latRad)
        let hRad = headingDeg * .pi / 180.0
        let cosH = cos(hRad)
        let sinH = sin(hRad)

        // Find closest vertex on route
        var bestIdx = 0
        var bestDist = Double.greatestFiniteMagnitude
        let originLoc = CLLocation(latitude: origin.latitude, longitude: origin.longitude)
        for (i, c) in routeCoords.enumerated() {
            let d = originLoc.distance(from: CLLocation(latitude: c.latitude, longitude: c.longitude))
            if d < bestDist {
                bestDist = d
                bestIdx = i
            }
        }

        var result: [(Int16, Int16)] = []
        let start = max(0, bestIdx - 1)
        for c in routeCoords[start...].prefix(32) {
            let eastM = (c.longitude - origin.longitude) * mPerDegLon
            let northM = (c.latitude - origin.latitude) * mPerDegLat
            // Rotate into rider heading-up frame: +X right, +Y ahead
            let dx = eastM * cosH - northM * sinH
            let dy = eastM * sinH + northM * cosH
            result.append((
                Int16(max(-3000, min(3000, Int(dx)))),
                Int16(max(-3000, min(3000, Int(dy))))
            ))
        }
        return result
    }

    static func encodeLane(valid: Bool, indications: [String]) -> UInt8 {
        var mask: UInt8 = valid ? 0x80 : 0x00
        for ind in indications {
            switch ind {
            case "straight":     mask |= 0x01
            case "left":         mask |= 0x02
            case "right":        mask |= 0x04
            case "slight left":  mask |= 0x08
            case "slight right": mask |= 0x10
            case "uturn":        mask |= 0x20
            default: break
            }
        }
        return mask
    }

    static func mapTurnIcon(type: String, modifier: String) -> UInt8 {
        if type == "roundabout" || type == "rotary" { return 8 }
        if type == "arrive" { return 11 }
        if type == "merge" { return 9 }
        if type == "fork" { return 10 }
        switch modifier {
        case "left":         return 1
        case "right":        return 2
        case "slight left":  return 3
        case "slight right": return 4
        case "sharp left":   return 5
        case "sharp right":  return 6
        case "uturn":        return 7
        default:             return 0
        }
    }
}

extension NavigationEngine: CLLocationManagerDelegate {
    func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        updateForLocation(locations.last)
    }

    func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
        errorMessage = error.localizedDescription
    }
}
