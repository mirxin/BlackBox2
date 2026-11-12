[Main]LaunchApk
|
[Service]AM
|call init_proc
[VApp]AttractBase
[Vapp]init_proc(vpid)
[VappNative] vmcore
[VappNative] vmpreload
|
[Service]reg_proc_(vpid)
|