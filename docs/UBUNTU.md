<!--
Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
-->
# Ubuntu / Debian Build Guide (Firmware)

## 1. Prerequisites
Ensure you have the required dependencies to install ESP-IDF:
```bash
sudo apt update
sudo apt install git wget flex bison gperf python3 python3-pip python3-venv cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0
```

## 2. Install ESP-IDF
OptiFi relies on ESP-IDF `v5.2` (or newer).
```bash
mkdir -p ~/esp
cd ~/esp
git clone -b v5.2.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
```

## 3. Build & Flash
Load the environment variables and flash the firmware:
```bash
. ~/esp/esp-idf/export.sh
cd path/to/optifi/firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```
*Note: Depending on your ESP32-S3 board, the port might be `/dev/ttyUSB0`.*
