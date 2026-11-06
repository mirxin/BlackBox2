完成一个插件系统
1.插件格式zip 包含boxplugin.json 包含插件api版本 插件ID(与文件名一致 名字必须英文) 插件名(限制更少) 描述 版本code(数字)、需要加载的dex的文件名 、插件入口包名+类名
2.app模块中增加管理插件的界面 可以添加插件(存在内部files/plugins下) 删除插件 应用启动时 将插件推送到应用的cache/plugins目录目录
3.ClientMain中加载cache目录下的所有插件(解压到cache/pluginname 加载配置文件所写的dex 加载插件)
4.插件入口实现BlackBoxPlugin接口 包含boolean onLoad(File pluginDir) 提供插件加载的目录(dex同目录)方便插件自己访问自身的资源文件 不提供unload
5.api严格对应1才加载
6.api1只提供简单的加载与Event 其余均交给插件自己
7.eg: 删除xxx插件时 删除每个应用的 cache/plugins/xxx.zip cache/xxx

完成一个插件模板
实现在:plugin-example 这个子模块中（源码在 plugins/plugin-example/）
包含一个打印Hello World的log 一个native模块 编译成so作为资源文件添加到zip中 在onLoad时加载

boxplugin.json示例
{
  "apiVersion": 1,
  "id": "example",
  "name": "示例插件",
  "description": "打印 Hello World 并加载 so",
  "versionCode": 1,
  "dex": "classes.dex",
  "mainClass": "com.example.plugin.Entry"
}

EVENT包含
onClientInit 即  BClient public void initProcess(ClientConfig clientConfig)
onClientBindApplication 即 BClient public void bindApplication(final String packageName, final String processName) {
