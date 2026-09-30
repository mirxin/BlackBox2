package xin.micro.blackbox.client.hook.proxies.am;

import android.app.ActivityManager;
import android.content.Intent;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.IBinder;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ComponentInfo;
import android.content.pm.ProviderInfo;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.StartActivityCompat;

import static android.content.pm.PackageManager.GET_META_DATA;

/**
 * Created by Milk on 4/21/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class CommonStub {
    public static final String TAG = "CommonStub";

    static class StartActivity extends MethodHook {
        @Override
        protected String getMethodName() {
            return "startActivity";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int intentIndex = getIntentIndex(method);
            if (intentIndex < 0 || intentIndex >= args.length) {
                return method.invoke(who, args);
            }
            Object arg = args[intentIndex];
            if (arg instanceof Intent) {
                Intent intent = (Intent) arg;
                if (intent.getParcelableExtra("_VM_|_target_") != null) {
                    return method.invoke(who, args);
                }
                if (ComponentUtils.isRequestInstall(intent)) {
                    intent.setData(FileProviderHandler.convertFileUri(BClient.getApplication(), intent.getData()));
                    return method.invoke(who, args);
                }
                String dataString = intent.getDataString();
                if (dataString != null && dataString.equals("package:" + BClient.getVPackageName())) {
                    intent.setData(Uri.parse("package:" + ProcessCore.getInstance().getHostPackageName()));
                }

                ResolveInfo resolveInfo = BPackageManager.get().resolveActivity(
                        intent,
                        GET_META_DATA,
                        StartActivityCompat.getResolvedType(args),
                        BClient.getUserId());
                if (resolveInfo == null) {
                    return method.invoke(who, args);
                }

                intent.setExtrasClassLoader(who.getClass().getClassLoader());
                BActivityManager.get().startActivityAms(BClient.getUserId(),
                        StartActivityCompat.getIntent(args),
                        StartActivityCompat.getResolvedType(args),
                        StartActivityCompat.getResultTo(args),
                        StartActivityCompat.getResultWho(args),
                        StartActivityCompat.getRequestCode(args),
                        StartActivityCompat.getFlags(args),
                        StartActivityCompat.getOptions(args));
                return 0;
            }
            return method.invoke(who, args);
        }

        private int getIntentIndex(Method method) {
            // 通过真实方法签名定位 Intent 参数，避免因系统版本新增参数导致下标错位
            Class<?>[] parameterTypes = method.getParameterTypes();
            for (int i = 0; i < parameterTypes.length; i++) {
                if (parameterTypes[i] == Intent.class) {
                    return i;
                }
            }
            return BuildCompat.isR() ? 3 : 2;
        }
    }

    static class StartActivities extends MethodHook {

        @Override
        protected String getMethodName() {
            return "startActivities";
        }

        //0.6.55 resolvedTypes 临时解决
        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int intentsIndex = findIntentsIndex(method);
            if (intentsIndex < 0 || intentsIndex >= args.length) {
                return method.invoke(who, args);
            }
            Intent[] intents = (Intent[]) args[intentsIndex];
            String[] resolvedTypes = args.length > intentsIndex + 1 && args[intentsIndex + 1] instanceof String[]
                    ? (String[]) args[intentsIndex + 1] : null;
            IBinder resultTo = args.length > intentsIndex + 2 && args[intentsIndex + 2] instanceof IBinder
                    ? (IBinder) args[intentsIndex + 2] : null;
            Bundle options = args.length > intentsIndex + 3 && args[intentsIndex + 3] instanceof Bundle
                    ? (Bundle) args[intentsIndex + 3] : null;

            if (intents == null || intents.length == 0 || !isSelf(intents)) {
                return method.invoke(who, args);
            }

            for (Intent intent : intents) {
                if (intent != null) {
                    intent.setExtrasClassLoader(who.getClass().getClassLoader());
                }
            }
            return BActivityManager.get().startActivities(BClient.getUserId(),
                    intents, resolvedTypes, resultTo, options);
        }

        private int findIntentsIndex(Method method) {
            Class<?>[] parameterTypes = method.getParameterTypes();
            for (int i = 0; i < parameterTypes.length; i++) {
                if (parameterTypes[i] == Intent[].class) {
                    return i;
                }
            }
            return -1;
        }
    }

    public static boolean isSelf(Intent intent) {
        if (intent == null) return false;
        ComponentName component = intent.getComponent();
        if (component == null || BClient.getVPackageName() == null) return false;
        return component.getPackageName().equals(BClient.getVPackageName());
    }

    public static boolean isSelf(Intent[] intent) {
        for (Intent intent1 : intent) {
            if (!isSelf(intent1)) {
                return false;
            }
        }
        return true;
    }

    static class ActivityResumed extends MethodHook {

        @Override
        protected String getMethodName() {
            return "activityResumed";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BActivityManager.get().onActivityResumed((IBinder) args[0]);
            return method.invoke(who, args);
        }
    }

    static class ActivityDestroyed extends MethodHook {

        @Override
        protected String getMethodName() {
            return "activityDestroyed";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BActivityManager.get().onActivityDestroyed((IBinder) args[0]);
            return method.invoke(who, args);
        }
    }

    static class FinishActivity extends MethodHook {

        @Override
        protected String getMethodName() {
            return "finishActivity";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            BActivityManager.get().onFinishActivity((IBinder) args[0]);
            return method.invoke(who, args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetCallingPackage}.
     * The server-side {@code ActivityStack} already tracks the real caller of each virtual
     * activity; this exposes it to the vapp (the system AMS would only know the host stub).
     */
    public static class GetCallingPackage extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getCallingPackage";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                return BActivityManager.get().getCallingPackage((IBinder) args[0]);
            }
            return method.invoke(who, args);
        }
    }

    /** Ported from VirtualBox {@code am/MethodProxies.GetCallingActivity}. */
    public static class GetCallingActivity extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getCallingActivity";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                return BActivityManager.get().getCallingActivity((IBinder) args[0]);
            }
            return method.invoke(who, args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetTasks}: patch the task list returned by the
     * system AMS so top/base activities point at the vapp's real activities (the system only knows
     * the host stub activities).
     */
    public static class GetTasks extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getTasks";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Object result = method.invoke(who, args);
            if (result instanceof List) {
                for (Object item : (List<?>) result) {
                    if (item instanceof ActivityManager.RunningTaskInfo) {
                        patch((ActivityManager.RunningTaskInfo) item);
                    }
                }
            }
            return result;
        }

        private static void patch(ActivityManager.RunningTaskInfo info) {
            try {
                ComponentName top = BActivityManager.get().getTaskTopActivity(info.id);
                if (top != null) {
                    info.topActivity = top;
                }
                ComponentName base = BActivityManager.get().getTaskBaseActivity(info.id);
                if (base != null) {
                    info.baseActivity = base;
                }
            } catch (Throwable ignored) {
                // best effort
            }
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetServices}: report the vapp's running
     * services (the server already rewrites process/service to the vapp) instead of the host's.
     */
    public static class GetServices extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getServices";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int maxNum = Integer.MAX_VALUE;
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                maxNum = (int) args[0];
            }
            RunningServiceInfo info = BActivityManager.get()
                    .getRunningServices(BClient.getVPackageName());
            List<android.app.ActivityManager.RunningServiceInfo> list =
                    info != null && info.mRunningServiceInfoList != null
                            ? info.mRunningServiceInfoList
                            : new ArrayList<android.app.ActivityManager.RunningServiceInfo>();
            if (maxNum > 0 && maxNum != Integer.MAX_VALUE && list.size() > maxNum) {
                return new ArrayList<>(list.subList(0, maxNum));
            }
            return list;
        }
    }
}
