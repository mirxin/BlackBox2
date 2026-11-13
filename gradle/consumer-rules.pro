
-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod

# 插件 ABI 与加载器：宿主按 boxplugin.json 里的入口类名字符串反射加载，
# 插件侧又按这些类型做 instanceof 判定，名字一改就全部失效。
-keep class xin.micro.blackbox.share.plugins.** { *; }
-keep class xin.micro.blackbox.lsplant.** { *; }
-keep class xin.micro.blackbox.client.hook.BinderProxy { *; }
-keep class xin.micro.blackbox.dexkit.** { *; }

# Xposed 支持已经搬进 plugins/plugin-xposed 插件，宿主 APK 里不再有
# de.robv.android.xposed.* —— 插件不跑 R8（见 gradle/plugin-common.gradle），
# 所以这些名字天然不会被混淆，不需要在这里 keep。

# Xposed 模块的类加载器对「非框架类」是子优先（XposedModuleClassLoader），但模块
# 没打包的依赖仍然会回退到宿主。宿主 APK 里的 Kotlin 标准库如果被 R8 改了名
# （典型：kotlin.jvm.internal.Intrinsics.e(...)），模块按官方签名调用就会
# NoSuchMethodError。Xposed 模块绝大多数是用 Kotlin 写的，因此必须把 stdlib 的
# 公开 API 名字保留下来 —— 否则任何「不打包 kotlin、直接用宿主那份」的模块必挂。
-keep class kotlin.jvm.internal.** { *; }
-keep class kotlin.jvm.functions.** { *; }
-keep class kotlin.Metadata { *; }
-keep class kotlin.Unit { *; }
-keep class kotlin.Result { *; }
-keep class kotlin.Pair { *; }
-keep class kotlin.Triple { *; }
-keep class kotlin.Lazy { *; }
-keep class kotlin.ranges.** { *; }
-keep class kotlin.text.** { *; }
-keep class kotlin.collections.** { *; }
-keep class kotlin.sequences.** { *; }
-keep class kotlin.coroutines.** { *; }
-keep class kotlin.properties.** { *; }
-keep class kotlin.io.** { *; }
-keep class kotlin.math.** { *; }
# 协程库同理（模块常用 kotlinx.coroutines）
-keep class kotlinx.coroutines.** { *; }
-keep interface kotlinx.coroutines.** { *; }

-keep class xin.micro.blackbox.client.hook.provider.** { *; }
-keep class xin.micro.blackbox.client.VMCore { *; }
-keep class xin.micro.blackbox.client.stub.** { *; }
-keep class mirror.** { *; }

-keep class android.accounts.** { *; }
-keep class android.app.** { *; }
-keep class android.content.** { *; }
-keep class android.database.** { *; }
-keep class android.location.** { *; }
-keep class android.net.** { *; }
-keep class android.os.** { *; }
-keep class com.android.internal.** { *; }

-keep class xin.micro.blackbox.BlackBoxCore { *; }
-keep class xin.micro.blackbox.entity.** { *; }

# native link：JNI 按类名/方法名/签名查找，R8 改名后 FindClass / GetMethodID 都会失败。
-keep class xin.micro.blackbox.server.link.LinkNative { *; }
-keep class xin.micro.blackbox.server.link.LinkEncapsulation { *; }
-keep class xin.micro.blackbox.server.link.BLinkManagerService { *; }
-keep class xin.micro.blackbox.server.link.ILinkManager { *; }
-keep class xin.micro.blackbox.server.link.ILinkManager$Stub { *; }
-keep class xin.micro.blackbox.server.link.ILinkManager$Stub$Proxy { *; }

