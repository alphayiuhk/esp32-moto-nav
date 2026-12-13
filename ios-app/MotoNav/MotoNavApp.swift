import SwiftUI
import MapKit

@main
struct MotoNavApp: App {
    @StateObject private var ble = BLEManager()
    @StateObject private var nav = NavigationEngine()

    var body: some Scene {
        WindowGroup {
            ContentView(ble: ble, nav: nav)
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

    @AppStorage("mapbox_token") private var mapboxToken = ""
    @State private var searchQuery = ""
    @State private var searchResults: [MKMapItem] = []

    var body: some View {
        NavigationView {
            Form {
                Section("ESP32-S3 MotoNav Link") {
                    HStack {
                        Circle()
                            .fill(ble.isConnected ? Color.green : Color.orange)
                            .frame(width: 10, height: 10)
                        Text(ble.statusText)
                            .font(.subheadline)
                        Spacer()
                        if !ble.isConnected {
                            Button("Scan") { ble.reconnect() }
                        }
                    }

                    if let pct = ble.espBatteryPercent {
                        HStack {
                            Text("ESP32 Battery")
                            Spacer()
                            Text("\(pct)% (\(String(format: "%.2f", Double(ble.espBatteryMv) / 1000.0))V)\(ble.espBatteryCharging ? " CHG" : "")")
                                .foregroundColor(pct <= 15 ? .red : .green)
                                .bold()
                        }
                    }
                }

                Section("Mapbox Token (Lane Guidance)") {
                    SecureField("pk.eyJ1...", text: $mapboxToken)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                }

                Section("Destination") {
                    HStack {
                        TextField("Search place (e.g. Tsim Sha Tsui)", text: $searchQuery)
                            .onSubmit { runSearch() }
                        Button("Search") { runSearch() }
                    }

                    ForEach(searchResults, id: \.self) { item in
                        Button {
                            nav.startNavigation(
                                to: item.placemark.coordinate,
                                mapboxToken: mapboxToken
                            )
                            searchResults = []
                        } label: {
                            VStack(alignment: .leading) {
                                Text(item.name ?? "Destination")
                                    .font(.headline)
                                if let title = item.placemark.title {
                                    Text(title)
                                        .font(.caption)
                                        .foregroundColor(.secondary)
                                }
                            }
                        }
                    }
                }

                if nav.isNavigating {
                    Section("Active Guidance") {
                        HStack {
                            Text("Next Road")
                            Spacer()
                            Text(nav.nextRoadName).bold()
                        }
                        HStack {
                            Text("Distance / Speed")
                            Spacer()
                            Text("\(nav.distanceToTurnM) m · \(nav.currentSpeedKmh) km/h")
                        }
                        Button("Stop Navigation", role: .destructive) {
                            nav.stopNavigation()
                        }
                    }
                }

                if let err = nav.errorMessage {
                    Section("Notice") {
                        Text(err).foregroundColor(.red).font(.caption)
                    }
                }
            }
            .navigationTitle("MotoNav S3")
        }
    }

    private func runSearch() {
        let req = MKLocalSearch.Request()
        req.naturalLanguageQuery = searchQuery
        MKLocalSearch(request: req).start { resp, _ in
            DispatchQueue.main.async {
                self.searchResults = resp?.mapItems ?? []
            }
        }
    }
}
