#!/usr/bin/env bash
# 构建 plugin-cfxf 插件并推送到设备 /sdcard，再让宿主安装。
#
# 用法：plugins/cfxf-build-install.sh
# 产物：plugins/plugin-cfxf/build/outputs/plugin/cfxf.zip
set -euo pipefail

rootDir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$rootDir"

./gradlew :plugin-cfxf:packagePlugin
adb push plugins/plugin-cfxf/build/outputs/plugin/cfxf.zip /sdcard

adb shell am broadcast -n xin.micro.blackboxa64/xin.micro.blackboxa.ControlApiReceiver \
  -a xin.micro.blackboxa64.API_CALL --es cmd "install" --es path "/sdcard/cfxf.zip"
