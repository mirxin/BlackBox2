#!/usr/bin/env bash
# 构建 plugin-xposed 插件并推送到设备 /sdcard。
#
# 用法：plugins/plugin-xposed-build-push.sh
# 产物：plugins/plugin-xposed/build/outputs/plugin/xposed.zip
set -euo pipefail

rootDir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$rootDir"

./gradlew :plugin-xposed:packagePlugin
adb push plugins/plugin-xposed/build/outputs/plugin/xposed.zip /sdcard
