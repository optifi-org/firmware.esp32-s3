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

# Run idf_monitor directly to avoid cmake/build checks and overwriting files
python "$IDF_PATH/tools/idf_monitor.py" -p "$LOG_PORT" -b 115200 --target esp32s3
