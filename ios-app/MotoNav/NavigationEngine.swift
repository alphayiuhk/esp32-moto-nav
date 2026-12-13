import Foundation
import CoreLocation
import Combine

enum NavFlowMode: Equatable {
    case idle
    case search
    case preview
    case navigating
}

struct PlaceResult: Identifiable, Codable, Equatable {
    let id: String
    let name: String
    let address: String
    let latitude: Double
    let longitude: Double

    var coordinate: CLLocationCoordinate2D {
        CLLocationCoordinate2D(latitude: latitude, longitude: longitude)
    }
}

struct RouteOption: Identifiable {
    let id: Int
    let etaMin: Int
    let distanceKm: Double
    let coords: [CLLocationCoordinate2D]
    let steps: [NavStepModel]
}

struct RideLogEntry: Identifiable, Codable, Equatable {
    let id: String
    let dateStr: String
    let destination: String
    let maxLeftDeg: Int
    let maxRightDeg: Int
    let maxSpeedKmh: Int
}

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
    @Published var flowMode: NavFlowMode = .idle
    @Published var isNavigating = false
    @Published var isLoading = false

    @Published var userLocation: CLLocationCoordinate2D?
    @Published var currentCourseDeg: Double = -1
    @Published var currentSpeedKmh = 0

    @Published var selectedPlace: PlaceResult?
    @Published var searchResults: [PlaceResult] = []
    @Published var recentPlaces: [PlaceResult] = []

    @Published var routeOptions: [RouteOption] = []
    @Published var selectedRouteIdx = 0
    @Published var routeCoords: [CLLocationCoordinate2D] = []
    @Published var previewEtaMin = 0
    @Published var previewDistanceKm: Double = 0

    @Published var rideLogs: [RideLogEntry] = []

    @Published var nextRoadName = "準備出發"
    @Published var distanceToTurnM = 0
    @Published var currentTurnIcon: UInt8 = 0
    @Published var currentLanes: [UInt8] = []
    @Published var errorMessage: String?

    @Published var recenterTrigger = 0
    @Published var fitRouteTrigger = 0

    private let locationMgr = CLLocationManager()
    private weak var ble: BLEManager?
    private var bleCancellable: AnyCancellable?
    private var bleReadyCancellable: AnyCancellable?
    private var steps: [NavStepModel] = []
    private var currentStepIdx = 0
    private var lastGeomSentAt = Date.distantPast
    private var lastRerouteAt = Date.distantPast
    private var lastRoadSent = ""
    private var lastRoadSentAt = Date.distantPast
    private var activeMapboxToken = ""
    private var activeAvoidTolls = false

    private var sessionMaxLeft = 0
    private var sessionMaxRight = 0
    private var sessionMaxSpeed = 0

    private static let recentKey = "motonav_recent_places_v2"
    private static let rideLogsKey = "motonav_ride_logs_v2"

    override init() {
        super.init()
        loadRecentPlaces()
        loadRideLogs()
        locationMgr.delegate = self
        locationMgr.desiredAccuracy = kCLLocationAccuracyBestForNavigation
        locationMgr.distanceFilter = 3
        locationMgr.allowsBackgroundLocationUpdates = true
        locationMgr.pausesLocationUpdatesAutomatically = false
    }

    func bind(ble: BLEManager) {
        self.ble = ble
        bleCancellable = ble.$espLeanDeg
            .receive(on: DispatchQueue.main)
            .sink { [weak self] deg in
                guard let self, self.isNavigating else { return }
                if deg < 0 && -deg > self.sessionMaxLeft {
                    self.sessionMaxLeft = -deg
                } else if deg > 0 && deg > self.sessionMaxRight {
                    self.sessionMaxRight = deg
                }
            }
        bleReadyCancellable = ble.$isReady
            .receive(on: DispatchQueue.main)
            .sink { [weak self] ready in
                guard let self, ready else { return }
                self.lastRoadSent = ""
                self.lastRoadSentAt = .distantPast
                self.lastGeomSentAt = .distantPast
                self.pushRealtimePacket(location: self.locationMgr.location)
            }
    }

    func requestLocationPermission() {
        locationMgr.requestAlwaysAuthorization()
        locationMgr.startUpdatingLocation()
    }

    func recenterCamera() {
        recenterTrigger += 1
    }

    // MARK: - Submit-Only Google Places Text Search (zh-HK, Zero Autocomplete)

    func searchPlaces(query: String, googleApiKey: String) {
        let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
        let key = googleApiKey.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        guard !key.isEmpty else {
            errorMessage = "請先喺設定輸入 Google Maps API 金鑰。"
            return
        }

        guard let url = URL(string: "https://places.googleapis.com/v1/places:searchText") else { return }

        var body: [String: Any] = [
            "textQuery": trimmed,
            "languageCode": "zh-HK",
            "regionCode": "HK",
            "maxResultCount": 8
        ]
        if let u = userLocation ?? locationMgr.location?.coordinate {
            body["locationBias"] = [
                "circle": [
                    "center": ["latitude": u.latitude, "longitude": u.longitude],
                    "radius": 20000.0
                ]
            ]
        }

        var req = URLRequest(url: url)
        req.httpMethod = "POST"
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        req.setValue(key, forHTTPHeaderField: "X-Goog-Api-Key")
        // Strict Pro SKU FieldMask (avoid Enterprise tier triggers)
        req.setValue("places.displayName,places.formattedAddress,places.location", forHTTPHeaderField: "X-Goog-FieldMask")
        req.httpBody = try? JSONSerialization.data(withJSONObject: body)

        isLoading = true
        errorMessage = nil

        URLSession.shared.dataTask(with: req) { [weak self] data, resp, err in
            DispatchQueue.main.async {
                guard let self else { return }
                self.isLoading = false
                if let err {
                    self.errorMessage = "搜尋失敗：\(err.localizedDescription)"
                    return
                }
                guard let data else { return }
                self.parseGooglePlaces(data: data, statusCode: (resp as? HTTPURLResponse)?.statusCode ?? 200)
            }
        }.resume()
    }

    private func parseGooglePlaces(data: Data, statusCode: Int) {
        guard let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            errorMessage = "Google Places 回應格式錯誤 (HTTP \(statusCode))"
            return
        }
        if let errObj = json["error"] as? [String: Any],
           let msg = errObj["message"] as? String {
            errorMessage = "Google Places 錯誤：\(msg)"
            return
        }
        let rawPlaces = json["places"] as? [[String: Any]] ?? []
        let parsed: [PlaceResult] = rawPlaces.compactMap { item in
            guard let loc = item["location"] as? [String: Any],
                  let lat = loc["latitude"] as? Double,
                  let lng = loc["longitude"] as? Double else {
                return nil
            }
            let disp = item["displayName"] as? [String: Any]
            let name = (disp?["text"] as? String) ?? "未知地點"
            let addr = (item["formattedAddress"] as? String) ?? "香港"
            return PlaceResult(
                id: "\(name)_\(lat)_\(lng)",
                name: name,
                address: addr,
                latitude: lat,
                longitude: lng
            )
        }
        self.searchResults = parsed
        if parsed.isEmpty {
            errorMessage = "搵唔到符合地點，請試吓其他關鍵字。"
        }
    }

    // MARK: - Mapbox Directions Preview, Alternative Routes & Authentic Lane Guidance

    func previewRoute(to place: PlaceResult, mapboxToken: String, avoidTolls: Bool) {
        let token = mapboxToken.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !token.isEmpty else {
            errorMessage = "請先喺設定輸入 Mapbox Token。"
            return
        }
        guard let origin = userLocation ?? locationMgr.location?.coordinate else {
            errorMessage = "等候 GPS 定位中，請稍候再試..."
            locationMgr.requestLocation()
            return
        }

        selectedPlace = place
        activeMapboxToken = token
        activeAvoidTolls = avoidTolls
        saveRecentPlace(place)
        requestMapboxRoute(origin: origin, destination: place.coordinate, token: token, avoidTolls: avoidTolls, startImmediately: false)
    }

    func updateAvoidTolls(_ avoidTolls: Bool, mapboxToken: String) {
        activeAvoidTolls = avoidTolls
        guard let place = selectedPlace else { return }
        let token = mapboxToken.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !token.isEmpty, let origin = userLocation ?? locationMgr.location?.coordinate else { return }
        requestMapboxRoute(origin: origin, destination: place.coordinate, token: token, avoidTolls: avoidTolls, startImmediately: (flowMode == .navigating))
    }

    func selectRouteOption(_ idx: Int) {
        guard idx >= 0 && idx < routeOptions.count else { return }
        selectedRouteIdx = idx
        let chosen = routeOptions[idx]
        routeCoords = chosen.coords
        steps = chosen.steps
        previewEtaMin = chosen.etaMin
        previewDistanceKm = chosen.distanceKm
        currentStepIdx = min(1, max(0, steps.count - 1))
        lastRoadSent = ""
        lastRoadSentAt = .distantPast
        lastGeomSentAt = .distantPast
        fitRouteTrigger += 1
    }

    func beginNavigation() {
        guard !steps.isEmpty else { return }
        currentStepIdx = min(1, max(0, steps.count - 1))
        sessionMaxLeft = 0
        sessionMaxRight = 0
        sessionMaxSpeed = 0
        lastRoadSent = ""
        lastRoadSentAt = .distantPast
        lastGeomSentAt = .distantPast
        isNavigating = true
        flowMode = .navigating
        recenterTrigger += 1
        if let loc = locationMgr.location {
            updateForLocation(loc)
        } else {
            let active = steps[currentStepIdx]
            distanceToTurnM = max(0, Int(active.distanceMeters))
            currentTurnIcon = active.turnIcon
            currentLanes = active.lanes
            nextRoadName = active.roadName
            pushRealtimePacket(location: nil)
        }
    }

    func cancelPreview() {
        isNavigating = false
        flowMode = .idle
        routeOptions = []
        routeCoords = []
        steps = []
        selectedPlace = nil
        currentLanes = []
        errorMessage = nil
    }

    func stopNavigation() {
        if isNavigating, (selectedPlace != nil || sessionMaxLeft > 0 || sessionMaxRight > 0 || sessionMaxSpeed > 0) {
            saveCurrentRideLog()
        }
        isNavigating = false
        flowMode = .idle
        routeOptions = []
        steps = []
        routeCoords = []
        selectedPlace = nil
        currentLanes = []
        nextRoadName = "已結束"
        pushRealtimePacket(location: locationMgr.location)
    }

    func clearRideLogs() {
        rideLogs = []
        UserDefaults.standard.removeObject(forKey: Self.rideLogsKey)
    }

    private func requestMapboxRoute(
        origin: CLLocationCoordinate2D,
        destination: CLLocationCoordinate2D,
        token: String,
        avoidTolls: Bool,
        startImmediately: Bool
    ) {
        let exclude = avoidTolls ? "&exclude=toll" : ""
        let urlStr = "https://api.mapbox.com/directions/v5/mapbox/driving-traffic/\(origin.longitude),\(origin.latitude);\(destination.longitude),\(destination.latitude)?alternatives=true&steps=true&geometries=geojson&overview=full&language=zh-Hant\(exclude)&access_token=\(token)"
        guard let url = URL(string: urlStr) else { return }

        isLoading = true
        errorMessage = nil

        URLSession.shared.dataTask(with: url) { [weak self] data, _, err in
            DispatchQueue.main.async {
                guard let self else { return }
                self.isLoading = false
                if let err {
                    self.errorMessage = "算路失敗：\(err.localizedDescription)"
                    return
                }
                guard let data else { return }
                self.parseMapboxDirections(data: data, startImmediately: startImmediately)
            }
        }.resume()
    }

    private func parseMapboxDirections(data: Data, startImmediately: Bool) {
        guard let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let routes = json["routes"] as? [[String: Any]],
              !routes.isEmpty else {
            errorMessage = "無法解析 Mapbox 路線資料。"
            return
        }

        var parsedOptions: [RouteOption] = []
        for (idx, route) in routes.prefix(3).enumerated() {
            guard let geom = route["geometry"] as? [String: Any],
                  let coordsRaw = geom["coordinates"] as? [[Double]],
                  let legs = route["legs"] as? [[String: Any]],
                  let leg = legs.first,
                  let rawSteps = leg["steps"] as? [[String: Any]] else {
                continue
            }

            let durationSec = route["duration"] as? Double ?? 0
            let distMeters = route["distance"] as? Double ?? 0
            let coords = coordsRaw.compactMap { pair -> CLLocationCoordinate2D? in
                guard pair.count >= 2 else { return nil }
                return CLLocationCoordinate2D(latitude: pair[1], longitude: pair[0])
            }
            let parsedSteps: [NavStepModel] = rawSteps.enumerated().map { sIdx, step in
                let maneuver = step["maneuver"] as? [String: Any] ?? [:]
                let locArr = maneuver["location"] as? [Double] ?? [0, 0]
                let mType = maneuver["type"] as? String ?? "turn"
                let mMod = maneuver["modifier"] as? String ?? "straight"
                let inst = maneuver["instruction"] as? String ?? ""
                let name = (step["name"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "前方路段"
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
                if sIdx > 0,
                   let prevInters = rawSteps[sIdx - 1]["intersections"] as? [[String: Any]],
                   let prevLast = prevInters.last {
                    if encodedLanes.isEmpty, let lanesArr = prevLast["lanes"] as? [[String: Any]] {
                        for lane in lanesArr.prefix(8) {
                            let valid = lane["valid"] as? Bool ?? false
                            let inds = lane["indications"] as? [String] ?? []
                            encodedLanes.append(Self.encodeLane(valid: valid, indications: inds))
                        }
                    }
                    if bearings.isEmpty, let bArr = prevLast["bearings"] as? [Int] {
                        bearings = bArr.prefix(6).map { Int16($0) }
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

            if !parsedSteps.isEmpty {
                parsedOptions.append(RouteOption(
                    id: idx,
                    etaMin: max(1, Int(ceil(durationSec / 60.0))),
                    distanceKm: distMeters / 1000.0,
                    coords: coords,
                    steps: parsedSteps
                ))
            }
        }

        guard !parsedOptions.isEmpty else {
            errorMessage = "搵唔到合適路線。"
            return
        }

        routeOptions = parsedOptions
        selectedRouteIdx = 0
        routeCoords = parsedOptions[0].coords
        steps = parsedOptions[0].steps
        previewEtaMin = parsedOptions[0].etaMin
        previewDistanceKm = parsedOptions[0].distanceKm
        currentStepIdx = min(1, max(0, steps.count - 1))

        if startImmediately {
            isNavigating = true
            flowMode = .navigating
            updateForLocation(locationMgr.location)
        } else {
            isNavigating = false
            flowMode = .preview
            fitRouteTrigger += 1
        }
    }

    // MARK: - Live Tracking, Rerouting & North-Up BLE Streaming

    private func updateForLocation(_ location: CLLocation?) {
        guard let loc = location else { return }
        userLocation = loc.coordinate
        currentCourseDeg = loc.course >= 0 ? loc.course : -1
        currentSpeedKmh = max(0, Int((loc.speed >= 0 ? loc.speed : 0) * 3.6))

        if isNavigating, !steps.isEmpty {
            if currentSpeedKmh > sessionMaxSpeed {
                sessionMaxSpeed = currentSpeedKmh
            }

            // Check off-route > 45m with 15s cooldown
            if !routeCoords.isEmpty,
               Date().timeIntervalSince(lastRerouteAt) >= 15.0,
               let place = selectedPlace,
               !activeMapboxToken.isEmpty {
                let minD = routeCoords.reduce(Double.greatestFiniteMagnitude) { best, coord in
                    min(best, loc.distance(from: CLLocation(latitude: coord.latitude, longitude: coord.longitude)))
                }
                if minD > 45.0 {
                    lastRerouteAt = Date()
                    requestMapboxRoute(
                        origin: loc.coordinate,
                        destination: place.coordinate,
                        token: activeMapboxToken,
                        avoidTolls: activeAvoidTolls,
                        startImmediately: true
                    )
                    return
                }
            }

            if currentStepIdx < steps.count - 1 {
                let target = CLLocation(latitude: steps[currentStepIdx].maneuverCoord.latitude,
                                        longitude: steps[currentStepIdx].maneuverCoord.longitude)
                if loc.distance(from: target) < 22 {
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

        let headingInt: Int16 = (location?.course ?? -1) >= 0 ? Int16(location!.course) : -1
        let etaVal = UInt16(max(1, previewEtaMin))

        ble.sendRealtime(
            navActive: isNavigating,
            camAlert: false,
            turnIcon: currentTurnIcon,
            speedKmh: UInt8(min(255, currentSpeedKmh)),
            distMeters: UInt16(min(65535, distanceToTurnM)),
            etaMinutes: isNavigating ? etaVal : 0,
            headingDeg: headingInt,
            camLimitKmh: 0,
            camDistM: 0,
            lanes: currentLanes,
            hour: hour,
            minute: minute
        )

        if nextRoadName != lastRoadSent || now.timeIntervalSince(lastRoadSentAt) >= 4.0 {
            if ble.sendRoadName(nextRoadName) {
                lastRoadSent = nextRoadName
                lastRoadSentAt = now
            }
        }

        if let originCoord = location?.coordinate ?? userLocation ?? routeCoords.first,
           now.timeIntervalSince(lastGeomSentAt) >= 1.5 {
            // Send North-Up (east_m, north_m) + True-North branch bearings for ESP32 50Hz IMU rotation
            let pts = computeNorthUpPoints(origin: originCoord)
            let branches = (currentStepIdx < steps.count) ? steps[currentStepIdx].branchBearings : []
            if ble.sendGeometry(points: pts, branchBearings: branches) {
                lastGeomSentAt = now
            }
        }
    }

    private func computeNorthUpPoints(origin: CLLocationCoordinate2D) -> [(Int16, Int16)] {
        guard !routeCoords.isEmpty else { return [] }
        let latRad = origin.latitude * .pi / 180.0
        let mPerDegLat = 111132.0
        let mPerDegLon = 111320.0 * cos(latRad)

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
            result.append((
                Int16(max(-3000, min(3000, Int(eastM)))),
                Int16(max(-3000, min(3000, Int(northM))))
            ))
        }
        return result
    }

    // MARK: - Persistence (Recent Places & Ride Logs)

    private func loadRecentPlaces() {
        guard let data = UserDefaults.standard.data(forKey: Self.recentKey),
              let saved = try? JSONDecoder().decode([PlaceResult].self, from: data) else { return }
        recentPlaces = saved
    }

    private func saveRecentPlace(_ place: PlaceResult) {
        var list = recentPlaces.filter { $0.id != place.id }
        list.insert(place, at: 0)
        if list.count > 8 { list = Array(list.prefix(8)) }
        recentPlaces = list
        if let data = try? JSONEncoder().encode(list) {
            UserDefaults.standard.set(data, forKey: Self.recentKey)
        }
    }

    private func loadRideLogs() {
        guard let data = UserDefaults.standard.data(forKey: Self.rideLogsKey),
              let saved = try? JSONDecoder().decode([RideLogEntry].self, from: data) else { return }
        rideLogs = saved
    }

    private func saveCurrentRideLog() {
        let df = DateFormatter()
        df.dateFormat = "MM/dd HH:mm"
        let entry = RideLogEntry(
            id: UUID().uuidString,
            dateStr: df.string(from: Date()),
            destination: selectedPlace?.name ?? nextRoadName,
            maxLeftDeg: sessionMaxLeft,
            maxRightDeg: sessionMaxRight,
            maxSpeedKmh: sessionMaxSpeed
        )
        var list = rideLogs
        list.insert(entry, at: 0)
        if list.count > 15 { list = Array(list.prefix(15)) }
        rideLogs = list
        if let data = try? JSONEncoder().encode(list) {
            UserDefaults.standard.set(data, forKey: Self.rideLogsKey)
        }
    }

    // MARK: - Helpers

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
        errorMessage = "定位失敗：\(error.localizedDescription)"
    }
}
