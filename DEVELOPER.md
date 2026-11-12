# 必须遵守的内容：

## io
`Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java`
是
`Bcore/box-native/src/main/jni/io/redirect.cpp`
的java实现 对这两个文件的逻辑改动必须同步

## lsplant hook
lsplant是供插件使用的
在主项目(Bcore)内极其不建议(禁止)使用 (如果有调试需要可以临时使用)

## Native
native 中使用了vmproload 覆盖AndroidAPP 与原生ELF的直接执行
所以 有些进程里是没有java space的 

## ALL
开发时 时刻清理工作区已经淘汰的代码 不用向后兼容 让代码始终干净