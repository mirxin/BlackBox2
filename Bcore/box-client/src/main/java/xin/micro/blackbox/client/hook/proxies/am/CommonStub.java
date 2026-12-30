/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.hook.proxies.am;

import static android.content.pm.PackageManager.GET_META_DATA;

import android.app.ActivityManager;
import android.app.Application;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.IBinder;

import java.util.ArrayList;
import java.util.List;

import mirror.android.content.pm.UserInfo;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.compat.StartActivityCompat;

/** Hook implementations shared by "activity" and "activity_task"; each stub owns its registrations. */
public final class CommonStub {

    private CommonStub() {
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

    /** Index of the first Intent in args; fallback is AM 2 / ATM 3. */
    static int intentIndex(Object[] args, int fallback) {
        if (args != null) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent) {
                    return i;
                }
            }
        }
        return fallback;
    }

    /** Index of the first Intent[] in args; fallback is AM 2 / ATM 3. */
    static int intentsIndex(Object[] args, int fallback) {
        if (args != null) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent[]) {
                    return i;
                }
            }
        }
        return fallback;
    }

    /** Hook that owns its reply; holds the service name ("activity" / "activity_task") for ask-real. */
    abstract static class ForwardingHook extends BinderMethodHook {
        protected final String service;

        ForwardingHook(String service) {
            this.service = service;
        }

        /** Re-enter the real service; nested transacts pass the native same-interface gate. */
        protected final Object askReal(String methodName, Object[] args) {
            return NativeCalls.callQuietly(service, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class StartActivity extends ForwardingHook {
        private static final String METHOD = "startActivity";
        // Fallback Intent index: AM 2, ATM 3.
        private final int fallbackIntentIndex;

        StartActivity(String service, int fallbackIntentIndex) {
            super(service);
            this.fallbackIntentIndex = fallbackIntentIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int intentIndex = intentIndex(args, fallbackIntentIndex);
            if (args == null || intentIndex < 0 || intentIndex >= args.length) {
                return askReal(METHOD, args);
            }
            MethodParameterUtils.replaceGuestCallingPackage(args);
            Object arg = args[intentIndex];
            if (!(arg instanceof Intent)) {
                return askReal(METHOD, args);
            }
            Intent intent = (Intent) arg;
            if (intent.getParcelableExtra("_VM_|_target_") != null) {
                return askReal(METHOD, args);
            }
            if (ComponentUtils.isRequestInstall(intent)) {
                // Install requests may carry guest-owned file/content URIs; sanitize before forwarding.
                args[intentIndex] = FileProviderHandler.sanitizeIntent(intent);
                return askReal(METHOD, args);
            }
            String dataString = intent.getDataString();
            if (dataString != null && dataString.equals("package:" + BClient.getVPackageName())) {
                intent.setData(Uri.parse("package:" + ClientCore.getInstance().getHostPackageName()));
            }

            ResolveInfo resolveInfo = BPackageManager.get().resolveActivity(
                    intent,
                    GET_META_DATA,
                    StartActivityCompat.getResolvedType(args),
                    BClient.getUserId());
            if (resolveInfo == null) {
                // Target not in sandbox (share panel / real app): forward with host URIs or real ATMS rejects them.
                args[intentIndex] = FileProviderHandler.sanitizeIntent(intent);
                return askReal(METHOD, args);
            }

            intent.setExtrasClassLoader(Intent.class.getClassLoader());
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
    }

    static final class StartActivities extends ForwardingHook {
        private static final String METHOD = "startActivities";
        // Fallback Intent[] index: AM 2, ATM 3.
        private final int fallbackIntentsIndex;

        StartActivities(String service, int fallbackIntentsIndex) {
            super(service);
            this.fallbackIntentsIndex = fallbackIntentsIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            int intentsIndex = intentsIndex(args, fallbackIntentsIndex);
            if (args == null || intentsIndex < 0 || intentsIndex >= args.length) {
                return askReal(METHOD, args);
            }
            MethodParameterUtils.replaceGuestCallingPackage(args);
            Intent[] intents = (Intent[]) args[intentsIndex];
            String[] resolvedTypes = args.length > intentsIndex + 1 && args[intentsIndex + 1] instanceof String[]
                    ? (String[]) args[intentsIndex + 1] : null;
            IBinder resultTo = args.length > intentsIndex + 2 && args[intentsIndex + 2] instanceof IBinder
                    ? (IBinder) args[intentsIndex + 2] : null;
            Bundle options = args.length > intentsIndex + 3 && args[intentsIndex + 3] instanceof Bundle
                    ? (Bundle) args[intentsIndex + 3] : null;

            if (intents == null || intents.length == 0) {
                return askReal(METHOD, args);
            }
            if (!isSelf(intents)) {
                // Forward as-is, swapping guest URIs for host FileProvider URIs; don't mutate guest's intents.
                Intent[] replaced = new Intent[intents.length];
                boolean changed = false;
                for (int i = 0; i < intents.length; i++) {
                    replaced[i] = FileProviderHandler.sanitizeIntent(intents[i]);
                    changed |= replaced[i] != intents[i];
                }
                if (changed) {
                    args[intentsIndex] = replaced;
                }
                return askReal(METHOD, args);
            }

            for (Intent intent : intents) {
                if (intent != null) {
                    intent.setExtrasClassLoader(Intent.class.getClassLoader());
                }
            }
            return BActivityManager.get().startActivities(BClient.getUserId(),
                    intents, resolvedTypes, resultTo, options);
        }
    }

    static final class ActivityResumed extends ForwardingHook {
        private static final String METHOD = "activityResumed";

        ActivityResumed(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                BActivityManager.get().onActivityResumed((IBinder) args[0]);
            }
            return askReal(METHOD, args);
        }
    }

    static final class ActivityDestroyed extends ForwardingHook {
        private static final String METHOD = "activityDestroyed";

        ActivityDestroyed(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                BActivityManager.get().onActivityDestroyed((IBinder) args[0]);
            }
            return askReal(METHOD, args);
        }
    }

    static final class FinishActivity extends ForwardingHook {
        private static final String METHOD = "finishActivity";

        FinishActivity(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                BActivityManager.get().onFinishActivity((IBinder) args[0]);
            }
            return askReal(METHOD, args);
        }
    }

    /** Server records the real caller; unknown falls back to real AMS. */
    static final class GetCallingPackage extends ForwardingHook {
        GetCallingPackage(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                String pkg = BActivityManager.get().getCallingPackage((IBinder) args[0]);
                if (pkg != null) {
                    return pkg;
                }
            }
            return askReal("getCallingPackage", args);
        }
    }

    /** Same null fallback as GetCallingPackage. */
    static final class GetCallingActivity extends ForwardingHook {
        GetCallingActivity(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                ComponentName component = BActivityManager.get().getCallingActivity((IBinder) args[0]);
                if (component != null) {
                    return component;
                }
            }
            return askReal("getCallingActivity", args);
        }
    }

    /** Patch top/base activities of real tasks to the guest's components (system knows only host stubs). */
    static final class GetTasks extends ForwardingHook {
        private static final String METHOD = "getTasks";

        GetTasks(String service) {
            super(service);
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

        @Override
        protected Object beforeHook(Object[] args) {
            // Ask real first (reentrancy gate gives the real list), then patch.
            Object result = askReal(METHOD, args);
            if (result instanceof List) {
                for (Object item : (List<?>) result) {
                    if (item instanceof ActivityManager.RunningTaskInfo) {
                        patch((ActivityManager.RunningTaskInfo) item);
                    }
                }
            }
            return result;
        }
    }

    /** Report the guest's running services instead of the host's. */
    static final class GetServices extends ForwardingHook {
        GetServices(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            int maxNum = Integer.MAX_VALUE;
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                maxNum = (int) args[0];
            }
            RunningServiceInfo info = BActivityManager.get()
                    .getRunningServices(BClient.getVPackageName());
            List<android.app.ActivityManager.RunningServiceInfo> list =
                    info != null && info.runningServiceInfoList != null
                            ? info.runningServiceInfoList
                            : new ArrayList<android.app.ActivityManager.RunningServiceInfo>();
            if (maxNum > 0 && maxNum != Integer.MAX_VALUE && list.size() > maxNum) {
                return new ArrayList<>(list.subList(0, maxNum));
            }
            return list;
        }
    }

    /** Fill missing label/icon from the guest app so recents shows the guest, not the host stub. */
    static final class SetTaskDescription extends ForwardingHook {
        private static final String METHOD = "setTaskDescription";

        SetTaskDescription(String service) {
            super(service);
        }

        private static Bitmap drawableToBitmap(Drawable drawable) {
            if (drawable == null) {
                return null;
            }
            if (drawable instanceof BitmapDrawable) {
                return ((BitmapDrawable) drawable).getBitmap();
            }
            int width = Math.max(1, drawable.getIntrinsicWidth());
            int height = Math.max(1, drawable.getIntrinsicHeight());
            Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(bitmap);
            drawable.setBounds(0, 0, canvas.getWidth(), canvas.getHeight());
            drawable.draw(canvas);
            return bitmap;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 1
                    && args[1] instanceof ActivityManager.TaskDescription) {
                ActivityManager.TaskDescription td = (ActivityManager.TaskDescription) args[1];
                String label = td.getLabel();
                Bitmap icon = td.getIcon();
                if (label == null || icon == null) {
                    Application app = BClient.getApplication();
                    if (app != null && app.getApplicationInfo() != null) {
                        PackageManager pm = app.getPackageManager();
                        if (label == null) {
                            CharSequence loaded = app.getApplicationInfo().loadLabel(pm);
                            if (loaded != null) {
                                label = loaded.toString();
                            }
                        }
                        if (icon == null) {
                            icon = drawableToBitmap(app.getApplicationInfo().loadIcon(pm));
                        }
                    }
                }
                if (label != null || icon != null) {
                    args[1] = new ActivityManager.TaskDescription(label, icon, td.getPrimaryColor());
                }
            }
            return askReal(METHOD, args);
        }
    }

    /** Task recreation blocked: always false. */
    static final class ShouldUpRecreateTask extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return false;
        }
    }

    static final class GetPackageProcessState extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            // ActivityManager.PROCESS_STATE_FOREGROUND_SERVICE (hidden constant)
            return 4;
        }
    }

    /** Single-user model: always true. */
    static final class IsUserRunning extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return true;
        }
    }

    static final class GetCurrentUser extends ForwardingHook {
        GetCurrentUser(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            try {
                if (UserInfo.ctor != null) {
                    int flags = UserInfo.FLAG_PRIMARY != null ? UserInfo.FLAG_PRIMARY.get() : 1;
                    return UserInfo.ctor.newInstance(0, "user", flags);
                }
            } catch (Throwable ignored) {
                // Fall back to real service; a null UserInfo would NPE in guest.
            }
            return askReal("getCurrentUser", args);
        }
    }

    static final class GetPackageForToken extends ForwardingHook {
        GetPackageForToken(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                String pkg = BActivityManager.get().getPackageForToken((IBinder) args[0]);
                if (pkg != null) {
                    return pkg;
                }
            }
            return askReal("getPackageForToken", args);
        }
    }

    /** Blocked: always false. */
    static final class StartNextMatchingActivity extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return false;
        }
    }
}
