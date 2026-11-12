
-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod

-keep class xin.micro.blackbox.client.plugins.** { *; }
-keep class xin.micro.blackbox.lsplant.** { *; }
-keep class xin.micro.blackbox.client.hook.BinderProxy { *; }
-keep class xin.micro.blackbox.dexkit.** { *; }

# Xposed 支持：模块侧的 de.robv.android.xposed.* 是**对外 ABI** —— 模块 APK 由
# 用户自己编译，里面的类名/方法名/字段名都是按未混淆的名字写死的；宿主 release
# 一混淆，模块的 hookMethod / XC_MethodHook 覆写就会全部失效（NoSuchMethodError /
# 抽象方法未实现）。同理 XposedHookEngine 里 LSPlant 的 JNI 入口按类名查找。
-keep class de.robv.android.xposed.** { *; }
-keep class xin.micro.blackbox.xposed.** { *; }
# 模块实现入口接口时用的是运行时 instanceof 判定，接口与实现都必须保留名字
-keep interface de.robv.android.xposed.** { *; }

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

