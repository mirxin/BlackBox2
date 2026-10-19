#!/usr/bin/env bash
set -e

# ./gradlew :boxdebug:assembleRelease
./gradlew :boxdebug:packagePlugin
adb push ./boxdebug/build/outputs/plugin/boxdebug.zip /sdcard