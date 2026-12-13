# ESP32-S3-Touch-LCD-1.83 Motorcycle Navigation (`MotoNav-S3`)

Complete **Windows + iPhone + Waveshare ESP32-S3-Touch-LCD-1.83** motorcycle navigation system featuring:
- **High-contrast 240×284 vector map + Lane Guidance** (LVGL v9, sunlight-readable black background)
- **Full Battery Management (`AXP2101`)**: real-time % & voltage on LCD + BLE `BatteryStatus`, safe 300mA LiPo charging, parked idle auto-dim (15%), and critical low-battery power-off
- **6-Axis IMU (`QMI8658`)**: live lean-angle gauge (`Max L / R`), motion wake-up
- **NimBLE GATT Server (`MotoNav-S3`)** + built-in Hong Kong demo route simulator when disconnected
- **Pure SwiftUI iOS Companion App** (written on Windows, built for free via GitHub Actions `macos-latest` into `MotoNav.ipa`, sideloaded via Windows **Sideloadly** / **SideStore**)

## Hardware Controls
- **PWR side button** (via AXP2101 short press): Cycle brightness (`100% -> 55% -> 25%`)
- **BOOT button (GPIO0)**:
  - Short press: Switch between **Map + Lanes** and **IMU Lean Angle + Battery** page
  - Long press (1.5s): Toggle **Ride Touch-Lock** (prevents rain ghost touches)
- **Touch (when unlocked)**:
  - Tap top bar: Cycle brightness
  - Tap map area: Cycle zoom (`100m -> 200m -> 500m`)
  - Tap bottom bar: Switch page

## Battery Wiring Note (`need battery !!`)
Connect a **3.7V LiPo battery (JST 1.2mm 2-pin)** to the board's battery header. `pmu_axp2101.c` enables the AXP2101 E-Gauge fuel gauge, VBAT/VBUS ADC, and a 300mA / 4.2V charge profile. Do **not** leave a LiPo battery mounted on a motorcycle parked in direct sunlight; use a quick-release mount or remove the battery and power from 12V ACC -> 5V USB-C.

## Build & Flash Firmware (Windows PowerShell + ESP-IDF v5.5.5)

```powershell
Remove-Item Env:MSYSTEM -EA SilentlyContinue
. 'C:\Espressif\tools\Microsoft.v5.5.5.PowerShell_profile.ps1' *> $null
cd c:\Users\alpha\Desktop\esp32\esp32-s3-moto-nav\firmware
idf.py build
idf.py -p COMx flash monitor
```

## Build & Install iOS App (No Mac Required)
1. Push this folder to a GitHub repository.
2. Open the **Actions** tab and run **Build iOS Companion IPA** (`macos-latest` builds `MotoNav.ipa` for free).
3. Download `MotoNav-ipa` on Windows and sideload `MotoNav.ipa` onto your iPhone with **Sideloadly** (or **SideStore** for Wi-Fi auto-refresh).
4. Paste a free **Mapbox Public Token** in the app, connect to `MotoNav-S3`, and start navigating.
