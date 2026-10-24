package xin.micro.blackbox.client.hook.proxies.notification;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.content.Context;
import android.os.Build;
import android.os.IInterface;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;

import mirror.android.app.NotificationManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgAndLastUserIdMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.managers.BNotificationManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * Notification manager.
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.notification.NotificationManagerStub}. Channel, enqueue and
 * cancel operations are routed through BlackBox's own server-side notification store
 * ({@code BNotificationManagerService}), which de-collides notification ids and renames channels/
 * groups per vapp. That store previously existed but was never called by any proxy (dead code) and
 * was inconsistent with the proxies; this wires both sides together.</p>
 *
 * <p>The admin/Zen/policy hooks and {@code getAppActiveNotifications} keep VirtualBox's precise
 * calling-package handling. {@code cancelAllNotifications} stays blocked because the server does not
 * expose a per-package cancel-all yet.</p>
 */
public class NotificationManagerStub extends BinderInvocationStub {

    public NotificationManagerStub() {
        super(serviceBinder());
    }

    @Override
    protected Object getWho() {
        return getServiceInterface();
    }

    private static IInterface getServiceInterface() {
        if (NotificationManager.getService == null) {
            return null;
        }
        try {
            return NotificationManager.getService.call();
        } catch (Throwable t) {
            return null;
        }
    }

    private static android.os.IBinder serviceBinder() {
        IInterface service = getServiceInterface();
        return service != null ? service.asBinder() : null;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        NotificationManager.sService.set((IInterface) getProxyInvocation());
        if (mirror.android.widget.Toast.sService != null) {
            mirror.android.widget.Toast.sService.set((IInterface) getProxyInvocation());
        }
        replaceSystemService(Context.NOTIFICATION_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();

        // --- routed through the server-side notification store -------------------------------
        addMethodHook(new EnqueueNotificationHook("enqueueNotification"));
        addMethodHook(new EnqueueNotificationHook("enqueueNotificationWithTag"));
        addMethodHook(new EnqueueNotificationHook("enqueueNotificationWithTagPriority"));
        addMethodHook(new CancelNotificationWithTagHook());

        addMethodHook(new CreateNotificationChannelsHook("createNotificationChannels",
                NotificationChannel.class));
        addMethodHook(new CreateNotificationChannelsHook("createNotificationChannelGroups",
                NotificationChannelGroup.class));
        addMethodHook(new GetChannelsHook("getNotificationChannels", true));
        addMethodHook(new GetChannelsHook("getNotificationChannelGroups", true));
        addMethodHook(new GetChannelsHook("getNotificationChannel", false));
        addMethodHook(new DeleteChannelHook("deleteNotificationChannel"));
        addMethodHook(new DeleteChannelHook("deleteNotificationChannelGroup"));

        // --- kept on the real service with precise package handling ---------------------------
        addMethodHook(new ReplaceCallingPkgMethodHook("enqueueToast"));
        addMethodHook(new ReplaceCallingPkgMethodHook("enqueueToastEx"));
        addMethodHook(new ReplaceCallingPkgMethodHook("cancelToast"));
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            addMethodHook(new ReplaceCallingPkgMethodHook("removeAutomaticZenRules"));
            addMethodHook(new ReplaceCallingPkgMethodHook("getImportance"));
            addMethodHook(new ReplaceCallingPkgMethodHook("areNotificationsEnabled"));
            addMethodHook(new ReplaceCallingPkgMethodHook("setNotificationPolicy"));
            addMethodHook(new ReplaceCallingPkgMethodHook("getNotificationPolicy"));
            addMethodHook(new ReplaceCallingPkgMethodHook("setNotificationPolicyAccessGranted"));
            addMethodHook(new ReplaceCallingPkgMethodHook("isNotificationPolicyAccessGranted"));
            addMethodHook(new ReplaceCallingPkgMethodHook("isNotificationPolicyAccessGrantedForPackage"));
        }
        if (BuildCompat.isSamsung()) {
            addMethodHook(new ReplaceCallingPkgMethodHook("removeEdgeNotification"));
        }
        if (BuildCompat.isOreo()) {
            addMethodHook(new ReplaceCallingPkgAndLastUserIdMethodHook("getNotificationChannelGroup"));
        }
        addMethodHook(new ReplaceCallingPkgMethodHook("setInterruptionFilter"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getPackageImportance"));
        // Android 15+ (promoted notifications). NotificationManager#canPostPromotedNotifications
        // sends the guest package name, but the real NotificationManagerService calls
        // checkCallerIsSameApp(pkg), which compares it against the host UID's packages and throws
        // "Package <guest> is not owned by uid <host>" (fatal in the guest process). Map the guest
        // package to the host package like the other hooks so the query reaches the real service.
        addMethodHook(new ReplaceCallingPkgMethodHook("canBePromoted"));
        addMethodHook(new GetAppActiveNotifications());
        addMethodHook(new CancelAllNotificationsHook());
        addMethodHook(new AreNotificationsEnabledForPackageHook());
        addMethodHook(new SetNotificationsEnabledForPackageHook());
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    // -----------------------------------------------------------------------------------------
    // helpers
    // -----------------------------------------------------------------------------------------

    private static int firstIndexOf(Object[] args, Class<?> type) {
        if (args == null) {
            return -1;
        }
        for (int i = 0; i < args.length; i++) {
            if (type.isInstance(args[i])) {
                return i;
            }
        }
        return -1;
    }

    private static String firstString(Object[] args) {
        int i = firstIndexOf(args, String.class);
        return i >= 0 ? (String) args[i] : null;
    }

    private static String lastString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof String) {
                return (String) args[i];
            }
        }
        return null;
    }

    private static void setIntArray(Object[] args, int value) {
        int i = firstIndexOf(args, int[].class);
        if (i >= 0 && args[i] instanceof int[]) {
            ((int[]) args[i])[0] = value;
        }
    }

    // -----------------------------------------------------------------------------------------
    // server-routed hooks
    // -----------------------------------------------------------------------------------------

    /** Routes enqueue to the server store (ported from VirtualBox's enqueue MethodProxies). */
    static class EnqueueNotificationHook extends MethodHook {
        private final String mName;

        EnqueueNotificationHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int idIndex = firstIndexOf(args, Integer.class);
            int notificationIndex = firstIndexOf(args, Notification.class);
            if (idIndex < 0 || notificationIndex < 0) {
                return method.invoke(who, args);
            }
            int id = (int) args[idIndex];
            Notification notification = (Notification) args[notificationIndex];
            BNotificationManager.get().enqueueNotificationWithTag(id, null, notification);
            setIntArray(args, id);
            return null;
        }
    }

    /** Routes cancel to the server store. */
    static class CancelNotificationWithTagHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "cancelNotificationWithTag";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int idIndex = firstIndexOf(args, Integer.class);
            if (idIndex < 0) {
                return null;
            }
            BNotificationManager.get().cancelNotificationWithTag((int) args[idIndex], null);
            return null;
        }
    }

    /** Routes channel/group creation to the server store. */
    static class CreateNotificationChannelsHook extends MethodHook {
        private final String mName;
        private final Class<?> mItemType;

        CreateNotificationChannelsHook(String name, Class<?> itemType) {
            this.mName = name;
            this.mItemType = itemType;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                for (Object arg : args) {
                    if (arg instanceof List) {
                        for (Object item : (List<?>) arg) {
                            if (item != null && mItemType.isInstance(item)) {
                                if (item instanceof NotificationChannel) {
                                    BNotificationManager.get()
                                            .createNotificationChannel((NotificationChannel) item);
                                } else {
                                    BNotificationManager.get()
                                            .createNotificationChannelGroup((NotificationChannelGroup) item);
                                }
                            }
                        }
                    }
                }
            }
            return null;
        }
    }

    /** Routes channel/group queries to the server store. */
    static class GetChannelsHook extends MethodHook {
        private final String mName;
        private final boolean mByPackage;

        GetChannelsHook(String name, boolean byPackage) {
            this.mName = name;
            this.mByPackage = byPackage;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (mByPackage) {
                String pkg = firstString(args);
                List<?> channels = "getNotificationChannelGroups".equals(mName)
                        ? BNotificationManager.get().getNotificationChannelGroups(pkg)
                        : BNotificationManager.get().getNotificationChannels(pkg);
                // On Android 11+ the AIDL declares these as ParceledListSlice, not List. The
                // in-process dynamic proxy bypasses parceling, so the raw List is returned straight
                // to the caller (e.g. NotificationManager.getNotificationChannel -> apply()), which
                // then casts it to ParceledListSlice. Convert it here to match the declared type.
                return wrapParceledListSlice(method, channels);
            }
            return BNotificationManager.get().getNotificationChannel(lastString(args));
        }

        private static Object wrapParceledListSlice(Method method, List<?> list) {
            if (!ParceledListSliceCompat.isReturnParceledListSlice(method)) {
                return list;
            }
            return ParceledListSliceCompat.create(list != null ? list : new ArrayList<>());
        }
    }

    /** Routes channel/group deletion to the server store. */
    static class DeleteChannelHook extends MethodHook {
        private final String mName;

        DeleteChannelHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String id = lastString(args);
            if ("deleteNotificationChannelGroup".equals(mName)) {
                BNotificationManager.get().deleteNotificationChannelGroup(id);
            } else {
                BNotificationManager.get().deleteNotificationChannel(id);
            }
            return null;
        }
    }

    /** Returns 0 without touching the real notification service. */
    static class BlockedMethodHook extends MethodHook {
        private final String mName;

        BlockedMethodHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return 0;
        }
    }

    /**
     * Ported from VirtualBox {@code MethodProxies.GetAppActiveNotifications}.
     */
    public static class GetAppActiveNotifications extends MethodHook {

        @Override
        protected String getMethodName() {
            return "getAppActiveNotifications";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                if (args.length > 0) {
                    args[0] = ProcessCore.getInstance().getHostPackageName();
                }
                if (args.length > 1) {
                    args[1] = 0;
                }
            }
            return method.invoke(who, args);
        }
    }

    /** Ported from VirtualBox {@code MethodProxies.CancelAllNotifications}. */
    static class CancelAllNotificationsHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "cancelAllNotifications";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String pkg = firstString(args);
            if (pkg != null && BPackageManager.get().isInstalled(pkg, BClient.getUserId())) {
                BNotificationManager.get().cancelAllNotification(pkg);
                return 0;
            }
            return method.invoke(who, args);
        }
    }

    /** Ported from VirtualBox {@code MethodProxies.AreNotificationsEnabledForPackage}. */
    static class AreNotificationsEnabledForPackageHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "areNotificationsEnabledForPackage";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String pkg = firstString(args);
            if (pkg == null || pkg.equals(ProcessCore.getInstance().getHostPackageName())) {
                return method.invoke(who, args);
            }
            return BNotificationManager.get().areNotificationsEnabledForPackage(pkg);
        }
    }

    /** Ported from VirtualBox {@code MethodProxies.SetNotificationsEnabledForPackage}. */
    static class SetNotificationsEnabledForPackageHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "setNotificationsEnabledForPackage";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String pkg = firstString(args);
            int enableIndex = firstIndexOf(args, Boolean.class);
            if (pkg == null || enableIndex < 0
                    || pkg.equals(ProcessCore.getInstance().getHostPackageName())) {
                return method.invoke(who, args);
            }
            BNotificationManager.get()
                    .setNotificationsEnabledForPackage(pkg, (Boolean) args[enableIndex]);
            return 0;
        }
    }
}
