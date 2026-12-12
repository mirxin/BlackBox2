
-keep class xin.micro.blackboxa.widget.** { *; }
-keep class xin.micro.blackboxa.App { *; }
# 清单里按名字引用的广播接收器（R8 通常会自动保留清单组件，这里显式声明一次）
-keep class xin.micro.blackboxa.ControlApiReceiver { *; }
-keep class xin.micro.blackboxa.view.** { *; }
-keep class xin.micro.blackboxa.databinding.** { *; }
-keepattributes SourceFile,LineNumberTable
-renamesourcefileattribute SourceFile
-dontwarn **
