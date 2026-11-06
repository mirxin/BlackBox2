//TODO: 此处文档过时 待更新
依赖严格按照
core<-client<-share

实际分层（以 settings.gradle / 各 build.gradle 为准）：

    app        -> Bcore, box-share, box-client
    Bcore      -> android-mirror, box-share, box-client, box-native
    box-client -> android-mirror, box-share, box-native
    box-share  -> android-mirror

关于 `<-main<-share //待实现`：仓库里从来没有 `:main` 这个 gradle 模块
（settings.gradle 只有 Bcore / android-mirror / lib-lsplant / box-share /
box-client / box-native / app / plugin-kirito / plugin-boxdebug / plugin-example），当年设想的
"main 只依赖 share" 这一层并不存在，各类入口直接落在 `:app` 与 `:Bcore` 里。
这里不再保留一条永远无法满足的待办，按现状记录。

    <-other // 后续新增模块请挂在叶子一侧，不要反向依赖 box-client
