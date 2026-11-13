#!/usr/bin/env bash
# 构建 plugin-kirito 插件并推送到设备 /sdcard。
#
# 用法：plugins/plugin-kirito-build-push.sh [设备序列号]
# 产物：plugins/plugin-kirito/build/outputs/plugin/kirito.zip
set -euo pipefail

rootDir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$rootDir"

./gradlew :plugin-kirito:packagePlugin
adb push plugins/plugin-kirito/build/outputs/plugin/kirito.zip /sdcard
