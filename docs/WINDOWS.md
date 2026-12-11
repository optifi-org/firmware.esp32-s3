<!--
Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
-->
# Windows Build Guide (Firmware)

## 1. Prerequisites
1. Download the **ESP-IDF Online Installer** from the [Espressif Website](https://dl.espressif.com/dl/esp-idf/).
2. Run the installer and select ESP-IDF version `v5.2.1` (or newer).
3. Ensure you select the **ESP32-S3** target during installation.

## 2. Build & Flash
1. Open the **ESP-IDF PowerShell Environment** (a shortcut should have been created on your desktop or Start Menu).
2. Navigate to the firmware directory:
```powershell
cd path\to\optifi\firmware
```
3. Build and flash the firmware (replace `COM3` with your board's COM port):
```powershell
idf.py set-target esp32s3
idf.py build
idf.py -p COM3 flash monitor
```

*(Alternatively, you can use the `idf.ps1` helper script included in the root directory).*
