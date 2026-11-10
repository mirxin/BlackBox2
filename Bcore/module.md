//TODO: 此处文档过时 待更新
依赖严格按照
core<-client<-share

实际分层（以 settings.gradle / 各 build.gradle 为准）：

    app        -> Bcore, box-share, box-client
    Bcore      -> android-mirror, box-share, box-client, box-native
    box-client -> android-mirror, box-share, box-native, box-xposed
    box-xposed -> box-share, box-native          (Xposed 支持，见 box-xposed/README.md)
    box-share  -> android-mirror

关于 `<-main<-share //待实现`：仓库里从来没有 `:main` 这个 gradle 模块
（settings.gradle 只有 Bcore / android-mirror / lib-lsplant / box-share /
box-client / box-native / box-xposed / app / plugin-kirito / plugin-boxdebug /
plugin-example），当年设想的 "main 只依赖 share" 这一层并不存在，各类入口直接落在
`:app` 与 `:Bcore` 里。这里不再保留一条永远无法满足的待办，按现状记录。

注意 `box-xposed` 的位置：它是 box-client 的**下游**（client 依赖它），
自己不能反向依赖 client —— 需要访客包名/进程名时由调用方作为参数传进去。

### box-xposed 与 lsplant 的关系

`DEVELOPER.md` 规定「lsplant 只给插件用，主项目内禁止使用」。Xposed 支持是该规则的
**唯一例外**，且被收敛到单个文件：`box-xposed/.../hook/XposedHookEngine.java`。
除它以外任何类（含 `box-xposed` 内部其它类）都不得 import `xin.micro.blackbox.lsplant.*`；
模块侧的 `de.robv.android.xposed.XposedBridge` 也只在内部转调它。

    <-other // 后续新增模块请挂在叶子一侧，不要反向依赖 box-client
