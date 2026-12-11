<!--
Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.
-->
# Arch Linux Build Guide (Firmware)

## 1. Prerequisites
Install the required dependencies from the official repositories:
```bash
sudo pacman -Syu
sudo pacman -S git wget flex bison gperf python python-pip python-virtualenv cmake ninja ccache libffi openssl dfu-util libusb
```

## 2. Install ESP-IDF
Clone and install the ESP-IDF toolchain:
```bash
mkdir -p ~/esp
cd ~/esp
git clone -b v5.2.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
```
*Note: Arch Linux uses Python 3 by default, so the install script works seamlessly.*

## 3. Build & Flash
Load the environment and flash the firmware:
```bash
. ~/esp/esp-idf/export.sh
cd path/to/optifi/firmware
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```
