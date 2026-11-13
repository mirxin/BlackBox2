
任务 对plugin进行升级
首先
plugins/plugin-example/src/main/plugin/boxplugin.json
中mainClass改为clientEntryClass
并增加
mainEntryClass
serviceEntryClass
让插件能在不同的地方使用 可空

然后将Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins
移动到Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins 并需要修改包名
ProcessCore(Bcore/box-share/src/main/java/xin/micro/blackbox/share/process/ProcessCore.java)中分别按照对应的ProcessType加载
由于修改了加载点
Bcore/box-client/src/main/java/xin/micro/blackbox/client/ClientMain.java中的loadPlugin不再需要了
同时
增加PluginApi这个类
将
Bcore/box-xposed 写为一个插件 不再作为核心组建之一
利用不同的Entry与Api实现注册界面 实现功能
附加：如果你有更好的想法 你可以对我的任务进行微调