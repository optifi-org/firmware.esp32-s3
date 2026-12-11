#!/bin/bash
# Copyright (c) 2024-2026 OptiFi Organization and Authorized Contributors. All Rights Reserved.
# Proprietary and Confidential. Restricted to OptiFi Organization and authorized contributors only.
# External AI/ML training, scraping, or model ingestion is strictly prohibited. See LICENSE.

set -e

# --- Configuration ---
LOG_PORT="/dev/ttyUSB0"
BAUD_RATE="921600"
export IDF_PATH=${IDF_PATH:-"/home/bread/esp/esp-idf"}

# --- Environment Check ---
if [ -f "$IDF_PATH/export.sh" ]; then
    . "$IDF_PATH/export.sh" > /dev/null 2>&1
else
    echo "Error: ESP-IDF not found at $IDF_PATH"
    exit 1
fi

# --- Clean Build ---
# We use fullclean + set-target to ensure the stack size change is applied
echo ">>> Preparing fresh build for ESP32-S3..."
rm -f sdkconfig
idf.py set-target esp32s3

# --- Build & Flash ---
echo ">>> Flashing via UART ($LOG_PORT)..."
idf.py -p "$LOG_PORT" -b "$BAUD_RATE" build flash

echo ""
echo "--------------------------------------------------------"
echo "BUILD & FLASH COMPLETE!"
echo "--------------------------------------------------------"
echo "1. Keep the UART cable ($LOG_PORT) for logs."
echo "2. Keep the NATIVE cable for the Bridge (lsusb)."
echo "3. Starting monitor now..."
echo "--------------------------------------------------------"
sleep 1

idf.py -p "$LOG_PORT" monitor
