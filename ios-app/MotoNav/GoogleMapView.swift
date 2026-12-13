import SwiftUI
import GoogleMaps
import CoreLocation

struct GoogleMapView: UIViewRepresentable {
    var routeCoords: [CLLocationCoordinate2D]
    var destination: CLLocationCoordinate2D?
    var userLocation: CLLocationCoordinate2D?
    var courseDeg: Double
    var isNavigating: Bool
    var recenterTrigger: Int
    var fitRouteTrigger: Int

    private static let darkStyleJSON = """
    [
      {"elementType":"geometry","stylers":[{"color":"#1d2c4d"}]},
      {"elementType":"labels.text.fill","stylers":[{"color":"#8ec3b9"}]},
      {"elementType":"labels.text.stroke","stylers":[{"color":"#1a3646"}]},
      {"featureType":"road","elementType":"geometry","stylers":[{"color":"#304a7d"}]},
      {"featureType":"road.highway","elementType":"geometry","stylers":[{"color":"#2c6675"}]},
      {"featureType":"water","elementType":"geometry","stylers":[{"color":"#0e1626"}]}
    ]
    """

    func makeCoordinator() -> Coordinator {
        Coordinator()
    }

    func makeUIView(context: Context) -> GMSMapView {
        let mapView = GMSMapView()
        let hkDefault = CLLocationCoordinate2D(latitude: 22.3027, longitude: 114.1772)
        mapView.camera = GMSCameraPosition(latitude: hkDefault.latitude, longitude: hkDefault.longitude, zoom: 13.5)
        mapView.isMyLocationEnabled = true
        mapView.isTrafficEnabled = true
        mapView.settings.myLocationButton = false
        mapView.settings.compassButton = false
        mapView.padding = UIEdgeInsets(top: 84, left: 12, bottom: 168, right: 12)
        if let style = try? GMSMapStyle(jsonString: Self.darkStyleJSON) {
            mapView.mapStyle = style
        }
        return mapView
    }

    func updateUIView(_ mapView: GMSMapView, context: Context) {
        let coord = context.coordinator

        // Update Polyline
        if coord.lastRouteCount != routeCoords.count ||
           coord.lastFirstLat != routeCoords.first?.latitude ||
           coord.lastLastLat != routeCoords.last?.latitude {
            coord.routePolyline?.map = nil
            coord.destMarker?.map = nil

            if routeCoords.count >= 2 {
                let path = GMSMutablePath()
                for c in routeCoords { path.add(c) }
                let poly = GMSPolyline(path: path)
                poly.strokeWidth = 6
                poly.strokeColor = UIColor(red: 0.23, green: 0.51, blue: 0.96, alpha: 1.0)
                poly.map = mapView
                coord.routePolyline = poly
            }
            if let dest = destination {
                let marker = GMSMarker(position: dest)
                marker.map = mapView
                coord.destMarker = marker
            }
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

    final class Coordinator {
        var routePolyline: GMSPolyline?
        var destMarker: GMSMarker?
        var lastRouteCount = 0
        var lastFirstLat: Double?
        var lastLastLat: Double?
        var lastRecenterTrigger = 0
        var lastFitTrigger = 0
        var didInitialCenter = false
        var lastFollowUpdate = Date.distantPast
    }
}
