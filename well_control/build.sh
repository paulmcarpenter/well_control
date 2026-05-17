#!/usr/bin/env bash
set -e

./gen_git_version.sh && \
arduino-cli compile --fqbn arduino:renesas_uno:unor4wifi . && \
arduino-cli upload -p /dev/cu.usbmodem2101 --fqbn arduino:renesas_uno:unor4wifi .
