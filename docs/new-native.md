docs/link.md
见文档 完成任务 将link在native中提升为必须组件 优先加载

Bcore/box-native/src/main/jni/io/exec_env.cpp 构造LD_PRELOAD 不再传递一堆环境变量 只传一个vpid 
PRELOAD正式开始时 直接向service注册 并传递vpid 由service根据vpid发放clientconfig
等到获取到clientconfig后 再继续PRELOAD