# ./gradlew :examplePlugin:assembleReleases
./gradlew :examplePlugin:packagePlugin
adb push ./examplePlugin/build/outputs/plugin/examplePlugin.zip /sdcard