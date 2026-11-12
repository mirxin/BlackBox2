# 这是一个没用的readme
我是Micro(mail@micro.xin) 一个继续开发这个项目的人 只能说 BlackBox很好我很喜欢 代码很久没维护 纯吐槽泄愤而已
以2026年的视角 BBox的代码真的 很烂很烂 at:(a5619e507226fcc630763f52b4f185604ea7d6c8)
这里的代码大抵是这样的
- --
|A.java
|-dir1\
|--B.java
|--dir2\
|---C.java

正常的开发观念是这样的
A->B->C
A用B B用C
但是BBox是这样的
A->C
C->A
B被两边用
这是真的 A特指(BlackBoxCore)
- --
这让代码之间的耦合强的离谱 牵一发动全身

其次是奇妙的变量名 用很久之前的变量名命名方法 匈牙利命名法（Hungarian Notation）
mContext - 成员变量
sContext - static变量
用就算了 还不完全遵守 基本就是和普通命名方法杂糅在一起 看的脑壳疼


核心技术实现大概类似fork自身

client.framework.***Manager.java[getService()->MainServices] ->IPC(By .aidl)->
BlackBoxService:process -> server./.***Service.java[by aidl-stub]

sevice:proc like
```
public class BPackageInstallerService extends IBPackageInstallerService.Stub{}
```


2026.7.19 完成Dobby的测试 意外的 没有出现错误

计划
1.调整Dobby 整理为box-native模块
2.使用dobby hook open重定向
3.Vapp增加调用attachBaseContext
4.推动BinderInvocationStubX的使用

2: Java Critical区不能使用NewStringUTF
 既定解决办法: 把BEnvironment在Native再实现一份 反正内容也不多

2026.10.3 - v0.7.20
刚刚解决了QQ"连不上网"的问题 (也算了结原项目README的"遗憾"了吧)
现在在重新整理项目分散的doc
然后留意到了 "前面吐槽的命名方法" 似乎是我错怪原作者了 骨骼Android Framework就是用这个框架的 :）
现在大抵是很多应用勉强能跑起来了

2026.11.7 v0.8.11
今天突然发现mt管理器可以正常打开了
这个问题最终也被解决了 (我都被这个兼容性震撼到了)