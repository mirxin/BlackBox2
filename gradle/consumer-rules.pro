
-keepattributes *Annotation*,Signature,InnerClasses,EnclosingMethod

-keep class xin.micro.blackbox.client.plugins.** { *; }
-keep class xin.micro.blackbox.lsplant.** { *; }
-keep class xin.micro.blackbox.client.hook.BinderProxy { *; }
-keep class xin.micro.blackbox.dexkit.** { *; }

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
-keep class xin.micro.blackbox.server.LinkNative { *; }
-keep class xin.micro.blackbox.server.LinkManager { *; }
-keep class xin.micro.blackbox.server.BLinkManagerService { *; }
-keep class xin.micro.blackbox.server.ILinkManager { *; }
-keep class xin.micro.blackbox.server.ILinkManager$Stub { *; }
-keep class xin.micro.blackbox.server.ILinkManager$Stub$Proxy { *; }

