#!/usr/bin/env bash
# 构建 plugin-boxdebug 插件并推送到设备 /sdcard。
#
# 用法：plugins/plugin-boxdebug-build-push.sh
# 产物：plugins/plugin-boxdebug/build/outputs/plugin/boxdebug.zip
set -euo pipefail

rootDir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$rootDir"

./gradlew :plugin-boxdebug:packagePlugin
adb push plugins/plugin-boxdebug/build/outputs/plugin/boxdebug.zip /sdcard
