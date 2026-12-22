# BusyESP firmware (Waveshare ESP32-C6-LCD-1.47)
cmake_minimum_required(VERSION 3.16)

# Build only what main needs. Wi-Fi, Bluetooth and 802.15.4 are never part of
# this build, so there is no radio code in the image at all.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(busyesp)
