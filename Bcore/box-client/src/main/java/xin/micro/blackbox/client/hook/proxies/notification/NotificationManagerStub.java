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
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceUidAndPackageMethodHook;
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
        // Android 16 起 NotificationManager#getNotificationChannelGroups 走 IpcDataCache，
        // 缓存查询直接调用 getNotificationChannelGroupsWithoutChannels(访客包名)。这个接口以前
        // 没有 hook，会带着访客包名落到真实 NotificationManagerService：
        //   checkCallerIsSameApp(com.tencent.tim) -> Package com.tencent.tim is not owned by
        //   uid <宿主 uid>
        // SecurityException 抛在 QQ_COMMON 线程（NotificationHandler 初始化）里，访客进程直接
        // 被杀。这里和 getNotificationChannelGroups 一样从服务端存储取，绝不落到真实服务。
        addMethodHook(new GetChannelsHook("getNotificationChannelGroupsWithoutChannels", true));
        addMethodHook(new GetConversationChannelHook());
        addMethodHook(new DeleteChannelHook("deleteNotificationChannel"));
        addMethodHook(new DeleteChannelHook("deleteNotificationChannelGroup"));

        // @hide 的 *ForPackage 系列：真实服务里是 enforceSystemOrSystemUI / checkCallerIsSystem
        // （只有 system 能调用），访客一调必抛 SecurityException。数据本来就在服务端存储里，
        // 直接按访客包名返回，语义与上面的公开接口保持一致。
        addMethodHook(new GetChannelsHook("getNotificationChannelsForPackage", true));
        addMethodHook(new GetChannelsHook("getNotificationChannelGroupsForPackage", true));
        // getNotificationChannelForPackage(pkg, uid, channelId, conversationId, includeDeleted)
        addMethodHook(new ChannelByIdHook("getNotificationChannelForPackage", 2, false));
        // getNotificationChannelGroupForPackage(groupId, pkg, uid)
        addMethodHook(new ChannelByIdHook("getNotificationChannelGroupForPackage", 0, true));
        // getPopulatedNotificationChannelGroupForPackage(pkg, uid, groupId, includeDeleted)
        addMethodHook(new ChannelByIdHook("getPopulatedNotificationChannelGroupForPackage", 2, true));
        addMethodHook(new CountChannelsHook("getNumNotificationChannelsForPackage"));
        addMethodHook(new CountChannelsHook("getDeletedChannelCount"));
        addMethodHook(new CountChannelsHook("getBlockedChannelCount"));
        addMethodHook(new CountChannelsHook("onlyHasDefaultChannel"));

        // 这些 @hide 接口同样是 system 身份校验（enforceSystemOrSystemUI /
        // checkCallerIsSystemOrSystemUiOrShell），访客调用会当场抛 SecurityException。写入落到服务端
        // 存储即可，读不到真实服务也无所谓。
        addMethodHook(new CreateNotificationChannelsHook("createNotificationChannelsForPackage",
                NotificationChannel.class));
        addMethodHook(new CreateNotificationChannelsHook("updateNotificationChannelForPackage",
                NotificationChannel.class));
        addMethodHook(new CreateNotificationChannelsHook("updateNotificationChannelGroupForPackage",
                NotificationChannelGroup.class));
        addMethodHook(new CreateNotificationChannelsHook(
                "createConversationNotificationChannelForPackage", NotificationChannel.class));

        // --- kept on the real service with precise package handling ---------------------------
        addMethodHook(new ReplaceCallingPkgMethodHook("enqueueToast"));
        addMethodHook(new ReplaceCallingPkgMethodHook("enqueueToastEx"));
        addMethodHook(new ReplaceCallingPkgMethodHook("cancelToast"));
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            addMethodHook(new ReplaceCallingPkgMethodHook("getImportance"));
            addMethodHook(new ReplaceCallingPkgMethodHook("areNotificationsEnabled"));
            addMethodHook(new ReplaceCallingPkgMethodHook("getNotificationPolicy"));
            addMethodHook(new ReplaceCallingPkgMethodHook("isNotificationPolicyAccessGranted"));
            addMethodHook(new ReplaceCallingPkgMethodHook("isNotificationPolicyAccessGrantedForPackage"));
        }
        // 勿扰 / 自动规则：真实服务里的守卫是 enforcePolicyAccess(uid) —— 先看
        // MANAGE_NOTIFICATIONS 权限，再查调用者 uid 是否被授权为「通知策略访问」的
        // condition provider。这两条访客都拿不到，换包名也救不了（enforcePolicyAccess(pkg)
        // 版本还会额外走 checkCallerIsSameApp(pkg)）。只能拦成「没有任何规则/策略」的空状态。
        addMethodHook(new FixedResultHook("getAutomaticZenRules", emptyParceledListSlice()));
        addMethodHook(new FixedResultHook("getAutomaticZenRule", null));
        // getAutomaticZenRuleState 返回 int（Condition.State），0 = STATE_UNKNOWN。
        addMethodHook(new FixedResultHook("getAutomaticZenRuleState", 0));
        addMethodHook(new FixedResultHook("addAutomaticZenRule", null));
        addMethodHook(new FixedResultHook("updateAutomaticZenRule", false));
        addMethodHook(new FixedResultHook("removeAutomaticZenRule", false));
        // removeAutomaticZenRules 的返回类型是 boolean，不能返回 null（代理会把 null 交给
        // 自动拆箱，访客侧直接 NPE）。
        addMethodHook(new FixedResultHook("removeAutomaticZenRules", false));
        addMethodHook(new FixedResultHook("setAutomaticZenRuleState", null));
        addMethodHook(new FixedResultHook("setInterruptionFilter", null));
        addMethodHook(new FixedResultHook("setNotificationPolicy", null));
        // setNotificationPolicyAccessGranted -> ...ForUser -> checkCallerIsSystemOrShell()，system 专属。
        addMethodHook(new FixedResultHook("setNotificationPolicyAccessGranted", null));
        // 其余 system 专属的勿扰读取接口：给空值，别让 SecurityException 冒到访客进程。
        // （ZenModeConfig 是 @SystemApi，编译期不可见，只能返回 null。）
        addMethodHook(new FixedResultHook("getZenModeConfig", null));
        addMethodHook(new FixedResultHook("getDefaultZenPolicy", null));
        addMethodHook(new FixedResultHook("setZenMode", null));
        addMethodHook(new FixedResultHook("setManualZenRuleDeviceEffects", null));
        addMethodHook(new FixedResultHook("matchesCallFilter", false));
        addMethodHook(new FixedResultHook("isInCall", false));
        // 其余「只有 system / sysui / shell 能调用」的边角接口。QQ/TIM 这类应用会在启动时成片
        // 探测这些能力（是否被降级、气泡是否可用、渠道是否被锁定等），任何一次未捕获的
        // SecurityException 都会直接杀掉访客进程，所以统一给类型正确的默认值。
        addMethodHook(new FixedResultHook("hasSentValidMsg", false));
        addMethodHook(new FixedResultHook("isInInvalidMsgState", false));
        addMethodHook(new FixedResultHook("hasUserDemotedInvalidMsgApp", false));
        addMethodHook(new FixedResultHook("setInvalidMsgAppDemoted", null));
        addMethodHook(new FixedResultHook("hasSentValidBubble", false));
        addMethodHook(new FixedResultHook("allowAssistantAdjustment", null));
        addMethodHook(new FixedResultHook("disallowAssistantAdjustment", null));
        addMethodHook(new FixedResultHook("setBubblesAllowed", null));
        addMethodHook(new FixedResultHook("areBubblesEnabled", false));
        addMethodHook(new FixedResultHook("isPermissionFixed", false));
        addMethodHook(new FixedResultHook("setNotificationPolicyAccessGrantedForUser", null));
        addMethodHook(new FixedResultHook("getAllowedNotificationAssistantForUser", null));
        addMethodHook(new FixedResultHook("setNASMigrationDoneAndResetDefault", null));
        addMethodHook(new FixedResultHook("isSystemConditionProviderEnabled", false));
        addMethodHook(new FixedResultHook("cleanUpCallersAfter", null));
        addMethodHook(new FixedResultHook("getEffectsSuppressor", null));
        addMethodHook(new FixedResultHook("unlockNotificationChannel", null));
        addMethodHook(new FixedResultHook("unlockAllNotificationChannels", null));
        addMethodHook(new FixedResultHook("getPackagesBypassingDnd", emptyParceledListSlice()));
        addMethodHook(new FixedResultHook("getNotificationHistory", null));

        if (BuildCompat.isSamsung()) {
            addMethodHook(new ReplaceCallingPkgMethodHook("removeEdgeNotification"));
        }
        if (BuildCompat.isOreo()) {
            addMethodHook(new GetChannelGroupHook());
        }
        // 注意：setInterruptionFilter / setNotificationPolicy 走的是 enforcePolicyAccess，
        // 换包名救不了（先 checkCallerIsSameApp 再 checkPolicyAccess，后者要求
        // MANAGE_NOTIFICATIONS 或 condition provider 身份），已在上面用 FixedResultHook 拦下，
        // 这里不能再注册 ReplaceCallingPkgMethodHook —— 同名 hook 后注册的会覆盖先注册的。
        addMethodHook(new ReplaceCallingPkgMethodHook("getPackageImportance"));
        // Android 15+ (promoted notifications). NotificationManager#canPostPromotedNotifications
        // sends the guest package name, but the real NotificationManagerService calls
        // checkCallerIsSameApp(pkg), which compares it against the host UID's packages and throws
        // "Package <guest> is not owned by uid <host>" (fatal in the guest process). Map the guest
        // package to the host package like the other hooks so the query reaches the real service.
        addMethodHook(new ReplaceCallingPkgMethodHook("canBePromoted"));
        // 同一类崩溃的其它入口：这些接口在 NotificationManagerService 里同样是
        // checkCallerIsSameApp/checkCallerIsSystemOrSameApp(pkg)，访客把 com.tencent.tim 传过去
        // 就会抛 "Package com.tencent.tim is not owned by uid <host>"。服务端包名换成宿主包名后
        // 能正常通过校验（返回值对这些接口来说没有副作用）。
        addMethodHook(new ReplaceCallingPkgMethodHook("isPackagePaused"));
        addMethodHook(new ReplaceCallingPkgMethodHook("areBubblesAllowed"));
        addMethodHook(new ReplaceCallingPkgMethodHook("shouldHideSilentStatusIcons"));
        addMethodHook(new ReplaceCallingPkgMethodHook("setNotificationDelegate"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getNotificationDelegate"));
        // canNotifyAsPackage(callingPkg, targetPkg, userId)：只换第一个包名，targetPkg 保持访客包，
        // 于是 callingPkg == host、targetPkg != host，服务端走 delegate 查询返回 false，不会崩。
        addMethodHook(new ReplaceCallingPkgMethodHook("canNotifyAsPackage"));
        // getBubblePreferenceForPackage(String pkg, int uid)：成对改写包名 + uid。
        addMethodHook(new ReplaceUidAndPackageMethodHook("getBubblePreferenceForPackage", 0));
        addMethodHook(new GetAppActiveNotifications());
        addMethodHook(new CancelAllNotificationsHook());
        addMethodHook(new AreNotificationsEnabledForPackageHook());
        addMethodHook(new SetNotificationsEnabledForPackageHook("setNotificationsEnabledForPackage"));
        // setNotificationsEnabledWithImportanceLockForPackage 在真实服务里直接转调
        // setNotificationsEnabledForPackage（enforceSystemOrSystemUI，访客必抛），别名同样走存储。
        addMethodHook(new SetNotificationsEnabledForPackageHook(
                "setNotificationsEnabledWithImportanceLockForPackage"));

        // --- 监听器 / 助理（ComponentName 参数，无法靠换包名偷懒） ----------------------------
        // 这些都是 checkCallerIsSystemOrSameApp(component.getPackageName()) 或 checkCallerIsSystem，
        // 访客把「自己包名 + 组件」传过去就会抛 "Package <guest> is not owned by uid <host>"。
        // 访客本来就不可能成为系统的 NotificationListener / 助理，把 ComponentName 的包名换成宿主
        // 包名后查询（结果通常为 false），或直接给一个安全默认值，都不会崩。
        addMethodHook(new ReplaceComponentPkgHook("isNotificationListenerAccessGranted"));
        addMethodHook(new ReplaceComponentPkgHook("isNotificationAssistantAccessGranted"));
        // requestBind* 换成宿主包名后虽然能通过 same-app 校验，但紧接着会去改宿主的监听器 /
        // 条件提供者状态（setComponentState），访客本来就不该有这种能力，直接当空操作。
        addMethodHook(new FixedResultHook("requestBindListener", null));
        addMethodHook(new FixedResultHook("requestUnbindListenerComponent", null));
        addMethodHook(new FixedResultHook("requestBindProvider", null));

        // --- 只有 system 能调用、且返回值是集合/布尔的接口：给类型正确的默认值 -----------------
        addMethodHook(new FixedResultHook("isNotificationListenerAccessGrantedForUser", false));
        addMethodHook(new FixedResultHook("hasEnabledNotificationListener", false));
        addMethodHook(new FixedResultHook("getRuleInstanceCount", 0));
        addMethodHook(new FixedResultHook("areChannelsBypassingDnd", false));
        addMethodHook(new FixedResultHook("getEnabledNotificationListenerPackages",
                new ArrayList<String>()));
        addMethodHook(new FixedResultHook("getEnabledNotificationListeners", new ArrayList<>()));
        addMethodHook(new FixedResultHook("getPackagesWithAnyChannels", new ArrayList<String>()));
        addMethodHook(new FixedResultHook("getAllowedAssistantAdjustments", new ArrayList<String>()));
        addMethodHook(new FixedResultHook("getAllowedNotificationAssistant", null));
        addMethodHook(new FixedResultHook("getDefaultNotificationAssistant", null));
        // set*/ForUser 这几个即使把 ComponentName 换成宿主包名也过不去：服务端在换包名之后还要
        // checkNotificationListenerAccess()（要求 MANAGE_NOTIFICATION_LISTENERS 权限，signature）
        // 或 enforceCallingPermission(INTERACT_ACROSS_USERS)，访客一律没有。直接拦成空操作。
        addMethodHook(new FixedResultHook("setNotificationListenerAccessGranted", null));
        addMethodHook(new FixedResultHook("setNotificationAssistantAccessGranted", null));
        addMethodHook(new FixedResultHook("setNotificationListenerAccessGrantedForUser", null));
        addMethodHook(new FixedResultHook("setNotificationAssistantAccessGrantedForUser", null));
        addMethodHook(new FixedResultHook("getRecentBlockedNotificationChannelGroupsForPackage",
                emptyParceledListSlice()));
        addMethodHook(new FixedResultHook("getConversations", emptyParceledListSlice()));
        addMethodHook(new FixedResultHook("getConversationsForPackage", emptyParceledListSlice()));
        addMethodHook(new FixedResultHook("getNotificationChannelsBypassingDnd",
                emptyParceledListSlice()));
        // void 返回值的 system-only 接口：拦下来即可，省得把 SecurityException 抛给访客。
        addMethodHook(new FixedResultHook("deleteNotificationHistoryItem", null));
        addMethodHook(new FixedResultHook("setHideSilentStatusIcons", null));
        addMethodHook(new FixedResultHook("silenceNotificationSound", null));
        addMethodHook(new FixedResultHook("clearData", null));
        // 角标 / 重要性锁定：checkCallerIsSystem()，同样与包名无关。
        addMethodHook(new FixedResultHook("canShowBadge", true));
        addMethodHook(new FixedResultHook("setShowBadge", null));
        addMethodHook(new FixedResultHook("isImportanceLocked", false));
        // ACCESS_NOTIFICATIONS 是 signature|privileged 权限，访客永远拿不到；真实服务会在
        // enforcePermission 阶段抛 SecurityException。返回空数组即可（应用自己发的通知本来也不在
        // 真实的 StatusBarManager 视角里）。
        addMethodHook(new FixedResultHook("getActiveNotifications",
                new android.service.notification.StatusBarNotification[0]));
        addMethodHook(new FixedResultHook("getActiveNotificationsWithAttribution",
                new android.service.notification.StatusBarNotification[0]));
        addMethodHook(new FixedResultHook("getHistoricalNotifications",
                new android.service.notification.StatusBarNotification[0]));
        addMethodHook(new FixedResultHook("getHistoricalNotificationsWithAttribution",
                new android.service.notification.StatusBarNotification[0]));
        // notifyConditions(pkg, provider, conditions)：真实服务第一句就是
        // mConditionProviders.checkServiceToken(provider)，访客的 provider token 从未被系统绑定，
        // 换包名之后照样会抛（而且抛的是 IllegalArgumentException/SecurityException 之外的
        // 内部异常）。访客不可能是 condition provider，直接当空操作。
        addMethodHook(new FixedResultHook("notifyConditions", null));
        // enqueueTextToast 是 Android 12+ 的文本 toast 入口，内部同样是 checkCallerIsSameApp(pkg)。
        addMethodHook(new ReplaceCallingPkgMethodHook("enqueueTextToast"));
    }

    private static Object emptyParceledListSlice() {
        try {
            return ParceledListSliceCompat.create(new ArrayList<>());
        } catch (Throwable t) {
            // 个别 ROM 上 ParceledListSlice 的 mirror 取不到，退回 null 也比注入期崩掉好。
            return null;
        }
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
                    // 有的接口直接收单个对象（updateNotificationChannelForPackage /
                    // updateNotificationChannelGroupForPackage / createConversationNotificationChannelForPackage），
                    // 有的收集合；两种形态都处理，避免再漏掉一条写入路径。
                    if (mItemType.isInstance(arg)) {
                        store(arg);
                        continue;
                    }
                    // Android 11 起 AIDL 声明的是 ParceledListSlice（createNotificationChannels /
                    // createNotificationChannelGroups 的 second 参数），不是裸 List；不解包的话
                    // 整个循环一次都不会进，渠道/分组创建被静默丢弃。两种形态都接受。
                    List<?> items = asList(arg);
                    if (items == null) {
                        continue;
                    }
                    for (Object item : items) {
                        if (item != null && mItemType.isInstance(item)) {
                            store(item);
                        }
                    }
                }
            }
            return null;
        }

        private void store(Object item) {
            if (item instanceof NotificationChannel) {
                BNotificationManager.get().createNotificationChannel((NotificationChannel) item);
            } else if (item instanceof NotificationChannelGroup) {
                BNotificationManager.get()
                        .createNotificationChannelGroup((NotificationChannelGroup) item);
            }
        }

        /** 裸 {@code List} 与 {@code ParceledListSlice} 都还原成 List，其它类型返回 null。 */
        private static List<?> asList(Object arg) {
            if (arg instanceof List) {
                return (List<?>) arg;
            }
            return ParceledListSliceCompat.getList(arg);
        }
    }

    /**
     * {@code getNotificationChannelGroup(String pkg, String groupId)}。
     *
     * <p>原来只是把包名换成宿主包名再落到真实服务，但真实服务里访客的渠道分组根本不存在
     * （宿主名下的分组是 {@code @black-group-<userId>} 后缀的另一套），拿回来的一定是
     * {@code null}；而 Android 16 的 {@code NotificationManager#getNotificationChannelGroup}
     * 走 IpcDataCache 时压根不会调用这个接口，只有走非缓存分支时才会。这里直接从服务端存储里
     * 按 id 查，既不产生跨包查询，也不会再撞上
     * {@code Package <guest> is not owned by uid <host>}。</p>
     */
    static class GetChannelGroupHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getNotificationChannelGroup";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            String groupId = lastString(args);
            if (groupId == null) {
                return null;
            }
            List<NotificationChannelGroup> groups =
                    BNotificationManager.get().getNotificationChannelGroups(resolveGuestPackage(args));
            if (groups == null) {
                return null;
            }
            for (NotificationChannelGroup group : groups) {
                if (group != null && groupId.equals(group.getId())) {
                    return group;
                }
            }
            return null;
        }
    }

    /**
     * {@code getConversationNotificationChannel(callingPkg, userId, pkg, channelId, ...)}。
     *
     * <p>服务端用 {@code canNotifyAsPackage(callingPkg, targetPkg, userId)} 判定，访客的
     * callingPkg 既不是宿主也不是目标包，会抛
     * {@code SecurityException: Pkg <guest> cannot read channels for ...}。这里退化成普通渠道
     * 查询（会话子渠道在访客侧本来也不由我们接管），保证返回类型正确且不会崩。</p>
     */
    static class GetConversationChannelHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getConversationNotificationChannel";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // 参数顺序固定为 (callingPkg, userId, pkg, channelId, returnParent, conversationId)，
            // 只有第 4 个（index 3）是渠道 id；不能简单取最后一个 String，那是 conversationId。
            String channelId = null;
            if (args != null && args.length > 3 && args[3] instanceof String) {
                channelId = (String) args[3];
            }
            return BNotificationManager.get().getNotificationChannel(channelId);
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

        /** Group 查询：{@code getNotificationChannelGroups} / {@code ...WithoutChannels}。 */
        private boolean isGroupQuery() {
            return mName != null && mName.startsWith("getNotificationChannelGroups");
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (mByPackage) {
                String pkg = resolveGuestPackage(args);
                List<?> channels;
                if (isGroupQuery()) {
                    channels = BNotificationManager.get().getNotificationChannelGroups(pkg);
                    if (mName.endsWith("WithoutChannels")) {
                        // 这个方法约定「只回分组头、不回渠道」，客户端随后会把缓存里的渠道按
                        // groupId 挂回来。带渠道返回会让 getGroupsWithChannels 把同一批渠道
                        // 再挂一遍，出现重复条目，所以先把渠道清空。
                        stripChannels(channels);
                    }
                } else {
                    channels = BNotificationManager.get().getNotificationChannels(pkg);
                }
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

        /**
         * 清空每个分组里的渠道，实现 {@code getNotificationChannelGroupsWithoutChannels} 的语义。
         *
         * <p>服务端存储里分组是带渠道的（{@code handleNotificationGroup} 会把子渠道一起写进去），
         * 而 Android 16 的 {@code NotificationManager} 拿到分组头之后会自己按 groupId 把渠道从
         * 渠道缓存里挂回去，所以这里只回分组头即可。走 binder 拿回来的是反序列化的副本，直接改
         * 不会污染服务端数据。{@code setChannels} 是 @hide 的，编译期不可见，这里用 mirror 字段
         * 取到内部的 List 再 clear。</p>
         */
        private static void stripChannels(List<?> groups) {
            if (groups == null || mirror.android.app.NotificationChannelGroup.mChannels == null) {
                return;
            }
            for (Object group : groups) {
                if (!(group instanceof NotificationChannelGroup)) {
                    continue;
                }
                try {
                    List<NotificationChannel> channels =
                            mirror.android.app.NotificationChannelGroup.mChannels.get(
                                    (NotificationChannelGroup) group);
                    if (channels != null) {
                        channels.clear();
                    }
                } catch (Throwable ignored) {
                    // mirror 字段在个别 ROM 上取不到，保持原样即可，不影响功能。
                }
            }
        }
    }

    /**
     * 按 id 从服务端存储里查单个渠道 / 分组。
     *
     * <p>对应 {@code getNotificationChannelForPackage}、{@code getNotificationChannelGroupForPackage}、
     * {@code getPopulatedNotificationChannelGroupForPackage} 这三个 @hide 接口。它们在真实服务里
     * 由 {@code checkCallerIsSystem()} / {@code enforceSystemOrSystemUI()} 把关，访客调用一律
     * SecurityException（{@code 只有 system 能调用}），而且查的是真实服务里宿主名下的渠道，
     * 与访客的存储本来就不是一回事。这里直接查服务端存储。</p>
     */
    static class ChannelByIdHook extends MethodHook {
        private final String mName;
        private final int mIndex;
        private final boolean mGroup;

        ChannelByIdHook(String name, int index, boolean group) {
            this.mName = name;
            this.mIndex = index;
            this.mGroup = group;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args == null || args.length <= mIndex || !(args[mIndex] instanceof String)) {
                return null;
            }
            String id = (String) args[mIndex];
            if (!mGroup) {
                return BNotificationManager.get().getNotificationChannel(id);
            }
            List<NotificationChannelGroup> groups =
                    BNotificationManager.get().getNotificationChannelGroups(resolveGuestPackage(args));
            if (groups == null) {
                return null;
            }
            for (NotificationChannelGroup group : groups) {
                if (group != null && id.equals(group.getId())) {
                    return group;
                }
            }
            return null;
        }
    }

    /**
     * 渠道计数的三个 @hide 接口，真实服务要求 system 身份：
     * {@code getNumNotificationChannelsForPackage}、{@code getDeletedChannelCount}、
     * {@code getBlockedChannelCount}。这里按服务端存储里的实际数量回答，绝不落到真实服务。
     */
    static class CountChannelsHook extends MethodHook {
        private final String mName;

        CountChannelsHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int count = 0;
            if ("getNumNotificationChannelsForPackage".equals(mName)
                    || "onlyHasDefaultChannel".equals(mName)) {
                List<NotificationChannel> channels =
                        BNotificationManager.get().getNotificationChannels(resolveGuestPackage(args));
                count = channels != null ? channels.size() : 0;
            }
            // 服务端存储没有「已删除 / 被屏蔽」这两个维度的记录，按 0 回答即可。
            // onlyHasDefaultChannel 的返回类型是 boolean，语义是「没有默认渠道之外的东西」。
            if (method != null && method.getReturnType() == boolean.class) {
                return count == 0;
            }
            return count;
        }
    }

    /**
     * 从参数里挑出「服务端存储的桶 key」用的访客包名。
     *
     * <p>不能直接用第一个 String：{@code getNotificationChannels(callingPkg, targetPkg, userId)}
     * 的第一个参数是 {@code Context#getOpPackageName()}，已经被 {@code ContextFixer} 改成了宿主包名，
     * 而服务端 {@code BNotificationManagerService} 是按<b>访客包名</b>分桶的（写入时取调用进程的
     * packageName）。所以这里优先选「已安装的访客包名」，一个都没有时退回当前访客包名。</p>
     */
    private static String resolveGuestPackage(Object[] args) {
        String hostPkg = ProcessCore.getInstance().getHostPackageName();
        if (args != null) {
            for (Object arg : args) {
                if (!(arg instanceof String)) {
                    continue;
                }
                String value = (String) arg;
                if (value.isEmpty() || value.equals(hostPkg)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    return value;
                }
            }
        }
        String vPkg = BClient.getVPackageName();
        return vPkg != null ? vPkg : hostPkg;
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
        private final String mName;

        SetNotificationsEnabledForPackageHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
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

    /**
     * 把参数里的 {@link android.content.ComponentName} 的包名换成宿主包名。
     *
     * <p>监听器 / 条件提供者那一族接口都是
     * {@code checkCallerIsSystemOrSameApp(component.getPackageName())}，或者干脆
     * {@code checkCallerIsSystem()}。访客传自己的组件名必然抛
     * {@code Package <guest> is not owned by uid <host>}。访客也不可能真的被系统绑定成监听器，
     * 所以换成宿主包名后继续调用即可：查询类接口返回 false 是正确语义，注册类接口会被系统忽略。</p>
     */
    static class ReplaceComponentPkgHook extends MethodHook {
        private final String mName;

        ReplaceComponentPkgHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                String hostPkg = ProcessCore.getInstance().getHostPackageName();
                for (int i = 0; i < args.length; i++) {
                    Object arg = args[i];
                    if (arg instanceof android.content.ComponentName) {
                        android.content.ComponentName component = (android.content.ComponentName) arg;
                        args[i] = new android.content.ComponentName(hostPkg,
                                component.getClassName());
                    }
                }
            }
            return method.invoke(who, args);
        }
    }

    /**
     * 直接返回指定结果的兜底 hook，用于「只有 system 能调用、访客永远不可能成功」的接口。
     *
     * <p>这些接口在真实服务里是 {@code checkCallerIsSystem()} /
     * {@code enforceSystemOrSystemUI(...)}，与包名无关，换包名也过不去；把它们拦下来返回一个
     * 类型正确的默认值，既不会把 SecurityException 抛给访客（对 QQ/TIM 这类在启动路径上探测
     * 通知策略的应用来说，一次未捕获的 SecurityException 就是进程崩溃），也不会改变任何真实状态。</p>
     */
    static class FixedResultHook extends MethodHook {
        private final String mName;
        private final Object mResult;

        FixedResultHook(String name, Object result) {
            this.mName = name;
            this.mResult = result;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return mResult;
        }
    }
}
