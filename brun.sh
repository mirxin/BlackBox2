# ./gradlew :examplePlugin:assembleReleases
./gradlew :examplePlugin:packagePlugin
adb push ./examplePlugin/build/outputs/plugin/kirito.zip /sdcard