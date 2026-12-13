import SwiftUI
import GoogleMaps
import CoreLocation

struct GoogleMapView: UIViewRepresentable {
    var routeOptions: [RouteOption]
    var selectedRouteIdx: Int
    var routeCoords: [CLLocationCoordinate2D]
    var destination: CLLocationCoordinate2D?
    var userLocation: CLLocationCoordinate2D?
    var courseDeg: Double
    var isNavigating: Bool
    var recenterTrigger: Int
    var fitRouteTrigger: Int
    var onSelectRoute: ((Int) -> Void)?

    private static let darkStyleJSON = """
    [
      {"elementType":"geometry","stylers":[{"color":"#1d2c4d"}]},
      {"elementType":"labels.text.fill","stylers":[{"color":"#8ec3b9"}]},
      {"elementType":"labels.text.stroke","stylers":[{"color":"#1a3646"}]},
      {"featureType":"road","stylers":[{"color":"#304a7d"}]},
      {"featureType":"road.highway","stylers":[{"color":"#2c6675"}]},
      {"featureType":"water","stylers":[{"color":"#0e1626"}]}
    ]
    """

    func makeCoordinator() -> Coordinator {
        Coordinator(onSelectRoute: onSelectRoute)
    }

    func makeUIView(context: Context) -> GMSMapView {
        let mapView = GMSMapView()
        let hkDefault = CLLocationCoordinate2D(latitude: 22.3027, longitude: 114.1772)
        mapView.camera = GMSCameraPosition(latitude: hkDefault.latitude, longitude: hkDefault.longitude, zoom: 13.5)
        mapView.isMyLocationEnabled = true
        mapView.isTrafficEnabled = true
        mapView.settings.myLocationButton = false
        mapView.settings.compassButton = false
        mapView.padding = UIEdgeInsets(top: 84, left: 12, bottom: 184, right: 12)
        mapView.delegate = context.coordinator
        if let style = try? GMSMapStyle(jsonString: Self.darkStyleJSON) {
            mapView.mapStyle = style
        }
        return mapView
    }

    func updateUIView(_ mapView: GMSMapView, context: Context) {
        let coord = context.coordinator
        coord.onSelectRoute = onSelectRoute

        // Rebuild Polylines when route selection or route geometry changes
        if coord.lastSelectedIdx != selectedRouteIdx ||
           coord.lastOptionCount != routeOptions.count ||
           coord.lastRouteCount != routeCoords.count ||
           coord.lastFirstLat != routeCoords.first?.latitude ||
           coord.lastLastLat != routeCoords.last?.latitude {
            for poly in coord.polylines { poly.map = nil }
            coord.polylines.removeAll()
            coord.destMarker?.map = nil

            if !isNavigating && routeOptions.count > 1 {
                for (idx, opt) in routeOptions.enumerated() where opt.coords.count >= 2 {
                    let path = GMSMutablePath()
                    for c in opt.coords { path.add(c) }
                    let poly = GMSPolyline(path: path)
                    let isSel = (idx == selectedRouteIdx)
                    poly.strokeWidth = isSel ? 7 : 5
                    poly.strokeColor = isSel
                        ? UIColor(red: 0.23, green: 0.51, blue: 0.96, alpha: 1.0)
                        : UIColor(red: 0.39, green: 0.45, blue: 0.55, alpha: 0.85)
                    poly.zIndex = isSel ? 2 : 1
                    poly.isTappable = true
                    poly.userData = idx
                    poly.map = mapView
                    coord.polylines.append(poly)
                }
            } else if routeCoords.count >= 2 {
                let path = GMSMutablePath()
                for c in routeCoords { path.add(c) }
                let poly = GMSPolyline(path: path)
                poly.strokeWidth = 6
                poly.strokeColor = UIColor(red: 0.23, green: 0.51, blue: 0.96, alpha: 1.0)
                poly.zIndex = 2
                poly.map = mapView
                coord.polylines.append(poly)
            }

            if let dest = destination {
                let marker = GMSMarker(position: dest)
                marker.map = mapView
                coord.destMarker = marker
            }

            coord.lastSelectedIdx = selectedRouteIdx
            coord.lastOptionCount = routeOptions.count
            coord.lastRouteCount = routeCoords.count
            coord.lastFirstLat = routeCoords.first?.latitude
            coord.lastLastLat = routeCoords.last?.latitude
        }

        // Fit preview bounds when requested
        if coord.lastFitTrigger != fitRouteTrigger {
            coord.lastFitTrigger = fitRouteTrigger
            if routeCoords.count >= 2 {
                var bounds = GMSCoordinateBounds()
                for c in routeCoords {
                    bounds = bounds.includingCoordinate(c)
                }
                let update = GMSCameraUpdate.fit(bounds, withPadding: 48)
                mapView.animate(with: update)
            }
        }

        // Explicit recenter button or initial lock
        if coord.lastRecenterTrigger != recenterTrigger {
            coord.lastRecenterTrigger = recenterTrigger
            if let u = userLocation {
                let cam = GMSCameraPosition(
                    latitude: u.latitude,
                    longitude: u.longitude,
                    zoom: isNavigating ? 16.5 : 15.0,
                    bearing: isNavigating && courseDeg >= 0 ? courseDeg : 0,
                    viewingAngle: isNavigating ? 35 : 0
                )
                mapView.animate(to: cam)
            }
        } else if !coord.didInitialCenter, let u = userLocation {
            coord.didInitialCenter = true
            let cam = GMSCameraPosition(latitude: u.latitude, longitude: u.longitude, zoom: 15.0)
            mapView.moveCamera(GMSCameraUpdate.setCamera(cam))
        } else if isNavigating, let u = userLocation {
            let now = Date()
            if now.timeIntervalSince(coord.lastFollowUpdate) >= 1.2 {
                coord.lastFollowUpdate = now
                let cam = GMSCameraPosition(
                    latitude: u.latitude,
                    longitude: u.longitude,
                    zoom: 16.5,
                    bearing: courseDeg >= 0 ? courseDeg : mapView.camera.bearing,
                    viewingAngle: 35
                )
                mapView.animate(to: cam)
            }
        }
    }

    final class Coordinator: NSObject, GMSMapViewDelegate {
        var onSelectRoute: ((Int) -> Void)?
        var polylines: [GMSPolyline] = []
        var destMarker: GMSMarker?
        var lastSelectedIdx = -1
        var lastOptionCount = 0
        var lastRouteCount = 0
        var lastFirstLat: Double?
        var lastLastLat: Double?
        var lastRecenterTrigger = 0
        var lastFitTrigger = 0
        var didInitialCenter = false
        var lastFollowUpdate = Date.distantPast

        init(onSelectRoute: ((Int) -> Void)?) {
            self.onSelectRoute = onSelectRoute
        }

        func mapView(_ mapView: GMSMapView, didTap overlay: GMSOverlay) {
            if let idx = overlay.userData as? Int {
                onSelectRoute?(idx)
            }
        }
    }
}
