# ./gradlew :examplePlugin:assembleReleases
./gradlew :plugin-kirito:packagePlugin
adb push ./examplePlugin/build/outputs/plugin/kirito.zip /sdcard