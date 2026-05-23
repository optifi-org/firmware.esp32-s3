# OptiFi ESP-IDF Firmware

This folder is the dedicated ESP-IDF application for the OptiFi ESP32-S3 firmware.

## Current scope

This application now implements the first Windows demo firmware path:

- Enumerates as the custom OptiFi TinyUSB vendor device
- Receives host data from USB Bulk OUT endpoint `0x01`
- Logs and inspects IPv4 receive batches over UART
- Reports WiFi station connection state over UART once credentials are filled in
- Leaves USB Bulk IN endpoint `0x81` reserved for later host-side support

## Planned milestones

1. USB vendor enumeration with VID `0x303A` and PID `0x4001`: implemented
2. Bulk OUT receive path on endpoint `0x01`: implemented
3. Basic IPv4 receive logging and timing: implemented
4. WiFi connection status reporting: implemented; enter credentials first
5. WiFi packet forwarding: planned
6. Future Bulk IN return path on endpoint `0x81`: planned

## Build

Typical ESP-IDF flow:

```bash
idf.py set-target esp32s3
idf.py build
idf.py flash
idf.py monitor
```

On this Windows workspace, the included PowerShell helper loads ESP-IDF `v6.0.1` before forwarding commands:

```powershell
.\idf.ps1 -B build-esp32s3 set-target esp32s3
.\idf.ps1 -B build-esp32s3 build
.\idf.ps1 -B build-esp32s3 flash monitor
```

## WiFi configuration

Set the demo network credentials in `main/optifi_config.h`:

```c
#define OPTIFI_WIFI_SSID "SET_YOUR_WIFI_SSID"
#define OPTIFI_WIFI_PASSWORD "SET_YOUR_WIFI_PASSWORD"
```

Until the placeholder SSID is changed, firmware logs that WiFi is not configured and continues running the USB demo.

## Windows demo validation

1. Flash the firmware and keep the UART monitor open.
2. Install the WinUSB driver for `OptiFi Hardware Bridge` through Zadig if it has not already been installed.
3. Run `windows-core` with the ESP32 connected.
4. Confirm the firmware prints a USB mount log with VID `0x303A` and PID `0x4001`.
5. Generate the existing ping test traffic and confirm UART shows `IPv4 ICMP` receive logs.

## Current transport notes

- `windows-core` is currently the primary host integration target.
- The host currently sends raw packet bytes to USB but does not yet implement the return path from firmware back to host.
- The host currently sends packet bytes without an OptiFi framing header. UART output reports USB receive batches; small validation packets such as ICMP are suitable for the first demo, while reliable large-packet reconstruction needs a later framing decision.
