import SwiftUI
import GoogleMaps

@main
struct MotoNavApp: App {
    @StateObject private var ble = BLEManager()
    @StateObject private var nav = NavigationEngine()

    var body: some Scene {
        WindowGroup {
            ContentView(ble: ble, nav: nav)
                .preferredColorScheme(.dark)
                .onAppear {
                    nav.bind(ble: ble)
                    nav.requestLocationPermission()
                }
        }
    }
}

struct ContentView: View {
    @ObservedObject var ble: BLEManager
    @ObservedObject var nav: NavigationEngine

    @AppStorage("google_api_key") private var googleApiKey = ""
    @AppStorage("mapbox_token") private var mapboxToken = ""
    @AppStorage("avoid_tolls") private var avoidTolls = false

    @State private var gmsConfiguredKey = ""
    @State private var setupDone = false
    @State private var showSettings = false
    @State private var searchInput = ""
    @State private var searchSubmitted = false
    @State private var modeBeforeSearch: NavFlowMode = .idle

    private var keysReady: Bool {
        !googleApiKey.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty &&
        !mapboxToken.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    var body: some View {
        Group {
            if !setupDone || !keysReady || gmsConfiguredKey.isEmpty {
                firstLaunchSetupView
            } else {
                activeMapExperience
            }
        }
        .onAppear {
            if keysReady {
                configureGoogleMapsIfPossible()
                setupDone = true
            }
        }
    }

    private func configureGoogleMapsIfPossible() {
        let gKey = googleApiKey.trimmingCharacters(in: .whitespacesAndNewlines)
        let mTok = mapboxToken.trimmingCharacters(in: .whitespacesAndNewlines)
        if !gKey.isEmpty && !mTok.isEmpty {
            googleApiKey = gKey
            mapboxToken = mTok
            if gmsConfiguredKey != gKey {
                GMSServices.provideAPIKey(gKey)
                gmsConfiguredKey = gKey
            }
            setupDone = true
        }
    }

    // MARK: - First Launch Key Setup Guard

    private var firstLaunchSetupView: some View {
        NavigationView {
            Form {
                Section("首次設定 API 金鑰") {
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Google Maps API 金鑰（Maps UI + Places 搜地）")
                            .font(.caption)
                            .foregroundColor(.secondary)
                        SecureField("AIzaSy...", text: $googleApiKey)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                    }
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Mapbox Token（算路 + 真實行車線）")
                            .font(.caption)
                            .foregroundColor(.secondary)
                        SecureField("pk.eyJ1...", text: $mapboxToken)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                    }
                }
                Section {
                    Button("儲存並開啟 Google Maps") {
                        configureGoogleMapsIfPossible()
                    }
                    .frame(maxWidth: .infinity)
                    .disabled(!keysReady)
                } footer: {
                    Text("個人用量建議於 Google Cloud Console 設 50 次/日配額上限，僅於按下「搜尋」時呼叫 Places API。")
                }
            }
            .navigationTitle("MotoNav S3 設定")
        }
    }

    // MARK: - Main Native Google Maps UI (4-Step Flow)

    private var activeMapExperience: some View {
        ZStack {
            GoogleMapView(
                routeOptions: nav.routeOptions,
                selectedRouteIdx: nav.selectedRouteIdx,
                routeCoords: nav.routeCoords,
                destination: nav.selectedPlace?.coordinate,
                userLocation: nav.userLocation,
                courseDeg: nav.currentCourseDeg,
                isNavigating: nav.isNavigating,
                recenterTrigger: nav.recenterTrigger,
                fitRouteTrigger: nav.fitRouteTrigger,
                onSelectRoute: { idx in
                    nav.selectRouteOption(idx)
                }
            )
            .ignoresSafeArea()

            VStack(spacing: 10) {
                if nav.flowMode == .navigating {
                    activeTurnBanner
                } else if nav.flowMode != .search {
                    idleTopBar
                }

                if let err = nav.errorMessage {
                    Text(err)
                        .font(.caption)
                        .foregroundColor(.white)
                        .padding(.horizontal, 12)
                        .padding(.vertical, 8)
                        .background(Color.red.opacity(0.9))
                        .clipShape(RoundedRectangle(cornerRadius: 10))
                }

                Spacer()

                if nav.flowMode != .search {
                    HStack {
                        Spacer()
                        Button {
                            nav.recenterCamera()
                        } label: {
                            Image(systemName: "location.fill")
                                .font(.system(size: 16, weight: .bold))
                                .foregroundColor(.blue)
                                .frame(width: 44, height: 44)
                                .background(.ultraThinMaterial)
                                .clipShape(Circle())
                                .overlay(Circle().stroke(Color.white.opacity(0.2), lineWidth: 1))
                        }
                    }

                    bottomFloatingCard
                }
            }
            .padding(.horizontal, 14)
            .padding(.top, 8)
            .padding(.bottom, 10)

            if nav.flowMode == .search {
                fullScreenSearchSheet
                    .transition(.move(edge: .bottom))
            }
        }
        .sheet(isPresented: $showSettings) {
            settingsSheet
        }
    }

    private var idleTopBar: some View {
        HStack(spacing: 10) {
            Button {
                openSearch()
            } label: {
                HStack(spacing: 8) {
                    Text("G")
                        .font(.subheadline.bold())
                        .foregroundColor(.blue)
                    Text("在此搜尋香港地點...")
                        .font(.subheadline)
                        .foregroundColor(.secondary)
                    Spacer()
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 12)
                .background(.ultraThinMaterial)
                .clipShape(Capsule())
                .overlay(Capsule().stroke(Color.white.opacity(0.18), lineWidth: 1))
            }

            Button {
                showSettings = true
            } label: {
                Image(systemName: "gearshape.fill")
                    .font(.system(size: 16))
                    .foregroundColor(.primary)
                    .frame(width: 44, height: 44)
                    .background(.ultraThinMaterial)
                    .clipShape(Circle())
                    .overlay(Circle().stroke(Color.white.opacity(0.18), lineWidth: 1))
            }
        }
    }

    private var activeTurnBanner: some View {
        HStack(spacing: 12) {
            Image(systemName: sfTurnSymbol(nav.currentTurnIcon))
                .font(.system(size: 24, weight: .bold))
                .foregroundColor(.white)
                .frame(width: 44, height: 44)
                .background(Color.green.opacity(0.35))
                .clipShape(RoundedRectangle(cornerRadius: 12))

            VStack(alignment: .leading, spacing: 2) {
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(nav.distanceToTurnM >= 1000
                         ? String(format: "%.1f 公里", Double(nav.distanceToTurnM) / 1000.0)
                         : "\(nav.distanceToTurnM) 米")
                        .font(.title3.bold())
                        .foregroundColor(.white)
                    if nav.currentLanes.count >= 2 && nav.distanceToTurnM <= 250 {
                        Text(lanePreviewText(nav.currentLanes))
                            .font(.caption.bold())
                            .foregroundColor(.green.opacity(0.95))
                    }
                }
                Text(nav.nextRoadName)
                    .font(.subheadline.weight(.semibold))
                    .foregroundColor(.white.opacity(0.92))
                    .lineLimit(1)
            }

            Spacer()

            Button {
                openSearch()
            } label: {
                Image(systemName: "magnifyingglass")
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundColor(.white)
                    .frame(width: 36, height: 36)
                    .background(Color.green.opacity(0.35))
                    .clipShape(Circle())
            }
        }
        .padding(12)
        .background(Color(red: 0.08, green: 0.33, blue: 0.18).opacity(0.96))
        .clipShape(RoundedRectangle(cornerRadius: 18))
        .overlay(RoundedRectangle(cornerRadius: 18).stroke(Color.green.opacity(0.5), lineWidth: 1))
        .shadow(radius: 8)
    }

    private var bottomFloatingCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                HStack(spacing: 6) {
                    Circle()
                        .fill(ble.isConnected ? Color.green : Color.orange)
                        .frame(width: 9, height: 9)
                    Text(ble.statusText)
                        .font(.caption.weight(.medium))
                        .lineLimit(1)
                    if !ble.isConnected {
                        Button("掃描") { ble.reconnect() }
                            .font(.caption.bold())
                    }
                }
                Spacer()
                if let pct = ble.espBatteryPercent {
                    Text("\(pct)% (\(String(format: "%.2f", Double(ble.espBatteryMv) / 1000.0))V)\(ble.espBatteryCharging ? " 充電中" : "")")
                        .font(.caption.bold())
                        .foregroundColor(pct <= 15 ? .red : .green)
                } else if ble.isConnected {
                    Text("純 USB 供電")
                        .font(.caption.bold())
                        .foregroundColor(.cyan)
                }
            }

            Divider()

            if nav.flowMode == .preview, let place = nav.selectedPlace {
                VStack(alignment: .leading, spacing: 8) {
                    HStack {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(place.name)
                                .font(.headline)
                                .lineLimit(1)
                            Text(String(format: "預計 %d 分鐘 · %.1f 公里 · Mapbox 實時路況", nav.previewEtaMin, nav.previewDistanceKm))
                                .font(.caption.weight(.semibold))
                                .foregroundColor(.blue)
                        }
                        Spacer()
                        Button("取消") {
                            nav.cancelPreview()
                        }
                        .font(.subheadline)
                        .foregroundColor(.secondary)
                    }

                    if nav.routeOptions.count > 1 {
                        ScrollView(.horizontal, showsIndicators: false) {
                            HStack(spacing: 8) {
                                ForEach(Array(nav.routeOptions.enumerated()), id: \.offset) { idx, opt in
                                    let isSel = (idx == nav.selectedRouteIdx)
                                    Button {
                                        nav.selectRouteOption(idx)
                                    } label: {
                                        Text("路線 \(idx + 1) · \(opt.etaMin)分")
                                            .font(.caption.bold())
                                            .foregroundColor(isSel ? .white : .secondary)
                                            .padding(.horizontal, 12)
                                            .padding(.vertical, 6)
                                            .background(isSel ? Color.blue.opacity(0.85) : Color(.secondarySystemBackground))
                                            .clipShape(Capsule())
                                            .overlay(Capsule().stroke(isSel ? Color.blue : Color.white.opacity(0.15), lineWidth: 1))
                                    }
                                }
                            }
                        }
                    }

                    HStack {
                        Toggle("避開收費隧道", isOn: $avoidTolls)
                            .font(.caption)
                            .onChange(of: avoidTolls) { newVal in
                                nav.updateAvoidTolls(newVal, mapboxToken: mapboxToken)
                            }
                        Spacer(minLength: 12)
                        Button {
                            nav.beginNavigation()
                        } label: {
                            Text(nav.isLoading ? "計算中..." : "開始導航")
                                .font(.subheadline.bold())
                                .foregroundColor(.white)
                                .padding(.horizontal, 18)
                                .padding(.vertical, 9)
                                .background(Color.blue)
                                .clipShape(Capsule())
                        }
                        .disabled(nav.isLoading)
                    }
                }
            } else if nav.flowMode == .navigating {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(nav.nextRoadName)
                            .font(.headline)
                            .lineLimit(1)
                        Text("剩餘 \(nav.previewEtaMin) 分鐘 · \(nav.currentSpeedKmh) km/h")
                            .font(.caption.weight(.semibold))
                            .foregroundColor(.blue)
                    }
                    Spacer()
                    Button {
                        nav.stopNavigation()
                    } label: {
                        Text("結束")
                            .font(.subheadline.bold())
                            .foregroundColor(.white)
                            .padding(.horizontal, 16)
                            .padding(.vertical, 8)
                            .background(Color.red)
                            .clipShape(Capsule())
                    }
                }
            } else {
                Text("點擊上方搜尋列輸入目的地（僅按搜尋先呼叫 Google API）")
                    .font(.caption)
                    .foregroundColor(.secondary)
            }
        }
        .padding(14)
        .background(.ultraThinMaterial)
        .clipShape(RoundedRectangle(cornerRadius: 20))
        .overlay(RoundedRectangle(cornerRadius: 20).stroke(Color.white.opacity(0.16), lineWidth: 1))
        .shadow(radius: 10)
    }

    // MARK: - Full-Screen Submit-Only Search Sheet

    private var fullScreenSearchSheet: some View {
        VStack(spacing: 12) {
            HStack(spacing: 8) {
                Button {
                    nav.flowMode = modeBeforeSearch
                } label: {
                    Image(systemName: "arrow.left")
                        .font(.system(size: 16, weight: .bold))
                        .frame(width: 38, height: 38)
                        .background(Color(.secondarySystemBackground))
                        .clipShape(Circle())
                }

                HStack(spacing: 6) {
                    TextField("輸入香港地點後按搜尋...", text: $searchInput)
                        .textInputAutocapitalization(.never)
                        .submitLabel(.search)
                        .onSubmit {
                            submitSearch()
                        }
                    if !searchInput.isEmpty {
                        Button {
                            searchInput = ""
                            searchSubmitted = false
                        } label: {
                            Image(systemName: "xmark.circle.fill")
                                .foregroundColor(.secondary)
                        }
                    }
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 9)
                .background(Color(.secondarySystemBackground))
                .clipShape(Capsule())

                Button("搜尋") {
                    submitSearch()
                }
                .font(.subheadline.bold())
                .foregroundColor(.white)
                .padding(.horizontal, 14)
                .padding(.vertical, 9)
                .background(Color.blue)
                .clipShape(Capsule())
            }
            .padding(.horizontal, 14)
            .padding(.top, 10)

            HStack {
                Text(searchSubmitted ? "Google Places 搜尋結果（已呼叫 1 次 API）" : "最近搜尋（本機快取 · 0 次 API）")
                    .font(.caption.weight(.semibold))
                    .foregroundColor(searchSubmitted ? .green : .secondary)
                Spacer()
                if nav.isLoading {
                    ProgressView().scaleEffect(0.8)
                }
            }
            .padding(.horizontal, 16)

            let items = searchSubmitted ? nav.searchResults : nav.recentPlaces
            ScrollView {
                LazyVStack(spacing: 8) {
                    ForEach(items) { place in
                        Button {
                            nav.previewRoute(to: place, mapboxToken: mapboxToken, avoidTolls: avoidTolls)
                        } label: {
                            HStack(spacing: 12) {
                                Image(systemName: searchSubmitted ? "mappin.circle.fill" : "clock.fill")
                                    .font(.title3)
                                    .foregroundColor(searchSubmitted ? .red : .blue)
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(place.name)
                                        .font(.subheadline.bold())
                                        .foregroundColor(.primary)
                                        .lineLimit(1)
                                    Text(place.address)
                                        .font(.caption)
                                        .foregroundColor(.secondary)
                                        .lineLimit(2)
                                }
                                Spacer()
                            }
                            .padding(12)
                            .background(Color(.secondarySystemBackground))
                            .clipShape(RoundedRectangle(cornerRadius: 14))
                        }
                    }
                }
                .padding(.horizontal, 14)
            }
        }
        .background(Color(.systemBackground).ignoresSafeArea())
    }

    private var settingsSheet: some View {
        NavigationView {
            Form {
                Section("Google Maps API 金鑰") {
                    SecureField("AIzaSy...", text: $googleApiKey)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                }
                Section("Mapbox Token（算路 + 行車線）") {
                    SecureField("pk.eyJ1...", text: $mapboxToken)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                }
                Section("路線偏好") {
                    Toggle("避開收費隧道 / 公路", isOn: $avoidTolls)
                        .onChange(of: avoidTolls) { newVal in
                            nav.updateAvoidTolls(newVal, mapboxToken: mapboxToken)
                        }
                }
                Section {
                    if nav.rideLogs.isEmpty {
                        Text("暫時未有行程紀錄，結束導航時會自動記錄最高傾角同車速。")
                            .font(.caption)
                            .foregroundColor(.secondary)
                    } else {
                        ForEach(nav.rideLogs) { entry in
                            HStack {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(entry.destination)
                                        .font(.subheadline.bold())
                                        .lineLimit(1)
                                    Text(entry.dateStr)
                                        .font(.caption2)
                                        .foregroundColor(.secondary)
                                }
                                Spacer()
                                VStack(alignment: .trailing, spacing: 2) {
                                    Text("左 \(entry.maxLeftDeg)° / 右 \(entry.maxRightDeg)°")
                                        .font(.caption.bold())
                                        .foregroundColor(.yellow)
                                    Text("最高 \(entry.maxSpeedKmh) km/h")
                                        .font(.caption2)
                                        .foregroundColor(.cyan)
                                }
                            }
                        }
                        Button("清除壓彎紀錄", role: .destructive) {
                            nav.clearRideLogs()
                        }
                    }
                } header: {
                    Text("壓彎紀錄（Ride Log）")
                }
            }
            .navigationTitle("導航與金鑰設定")
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("完成") {
                        configureGoogleMapsIfPossible()
                        showSettings = false
                    }
                }
            }
        }
    }

    private func openSearch() {
        modeBeforeSearch = (nav.flowMode == .search) ? modeBeforeSearch : nav.flowMode
        searchInput = ""
        searchSubmitted = false
        nav.flowMode = .search
    }

    private func submitSearch() {
        let q = searchInput.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !q.isEmpty else { return }
        searchSubmitted = true
        nav.searchPlaces(query: q, googleApiKey: googleApiKey)
    }

    private func sfTurnSymbol(_ icon: UInt8) -> String {
        switch icon {
        case 1, 5: return "arrow.turn.up.left"
        case 2, 6: return "arrow.turn.up.right"
        case 3:    return "arrow.up.left"
        case 4:    return "arrow.up.right"
        case 7:    return "arrow.uturn.left"
        case 8:    return "arrow.triangle.2.circlepath"
        case 11:   return "flag.checkered"
        default:   return "arrow.up"
        }
    }

    private func lanePreviewText(_ lanes: [UInt8]) -> String {
        lanes.prefix(5).map { mask -> String in
            if (mask & 0x04) != 0 { return "[↱]" }
            if (mask & 0x02) != 0 { return "[↰]" }
            if (mask & 0x10) != 0 { return "[↗]" }
            if (mask & 0x08) != 0 { return "[↖]" }
            return "[↑]"
        }.joined()
    }
}
