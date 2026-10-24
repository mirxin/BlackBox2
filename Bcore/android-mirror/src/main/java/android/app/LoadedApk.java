package mirror.android.app;

import android.app.Application;
import android.app.IServiceConnection;
import android.app.Instrumentation;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.IIntentReceiver;
import android.content.ServiceConnection;
import android.content.pm.ApplicationInfo;
import android.content.res.Resources;
import android.os.Handler;
import android.os.IInterface;

import java.io.File;
import java.lang.ref.WeakReference;

import mirror.MethodParams;
import mirror.RefBoolean;
import mirror.RefClass;
import mirror.RefMethod;
import mirror.RefObject;

public class LoadedApk {
    public static Class Class = RefClass.load(LoadedApk.class, "android.app.LoadedApk");
    public static RefObject<ApplicationInfo> mApplicationInfo;
    public static RefObject<Resources> mResources;
    @MethodParams({boolean.class, Instrumentation.class})
    public static RefMethod<Application> makeApplication;
    @MethodParams({ServiceConnection.class, Context.class, Handler.class, int.class})
    public static RefMethod<IServiceConnection> getServiceDispatcher;
    @MethodParams({Context.class, ServiceConnection.class})
    public static RefMethod<IServiceConnection> forgetServiceDispatcher;
    public static RefMethod<ClassLoader> getClassLoader;

    public static RefObject<Application> mApplication;

    public static RefObject<String> mLibDir;
    public static RefObject<String> mDataDir;
    public static RefObject<File> mDataDirFile;
    public static RefObject<File> mDeviceProtectedDataDirFile;
    public static RefObject<File> mCredentialProtectedDataDirFile;

    public static RefBoolean mSecurityViolation;

    /**
     * split APK（App Bundle）路径。LoadedApk 只在 setApplicationInfo() 里从
     * ApplicationInfo 读一次，之后 getResources() 通过 getSplitPaths() 用的就是这两个
     * 字段，所以替换 mApplicationInfo 时必须一起写，否则 split 里的资源永远进不了
     * Resources 的 AssetManager。
     */
    public static RefObject<String[]> mSplitResDirs;
    public static RefObject<String[]> mSplitAppDirs;

    public static class ReceiverDispatcher {
        public static Class Class = RefClass.load(ReceiverDispatcher.class, "android.app.LoadedApk$ReceiverDispatcher");
        public static RefMethod<IInterface> getIIntentReceiver;
        public static RefObject<BroadcastReceiver> mReceiver;
        public static RefObject<IIntentReceiver> mIIntentReceiver;

        public static class InnerReceiver {
            public static Class Class = RefClass.load(InnerReceiver.class, "android.app.LoadedApk$ReceiverDispatcher$InnerReceiver");
            public static RefObject<WeakReference> mDispatcher;
        }
    }

    public static class ServiceDispatcher {
        public static Class Class = RefClass.load(ServiceDispatcher.class, "android.app.LoadedApk$ServiceDispatcher");
        public static RefObject<ServiceConnection> mConnection;
        public static RefObject<Context> mContext;

        public static class InnerConnection {
            public static Class Class = RefClass.load(InnerConnection.class, "android.app.LoadedApk$ServiceDispatcher$InnerConnection");
            public static RefObject<WeakReference> mDispatcher;
        }
    }
}