package xin.micro.blackbox.client.hook.proxies.notification;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.content.ComponentName;
import android.service.notification.StatusBarNotification;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BNotificationManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code android.app.INotificationManager}（{@code ServiceManager} 名 {@code notification}）的
 * 全部 hook，走 native binder 拦截。
 *
 * <h3>两套语义，混起来必崩（见知识库 §3.5）</h3>
 * <ol>
 *   <li><b>渠道 / 分组读写全部走 BlackBox 自己的服务端存储</b>
 *       （{@code BNotificationManagerService}），<b>绝不</b>落到真实
 *       NotificationManagerService。这些接口在真实服务里是
 *       {@code checkCallerIsSameApp(pkg)} / {@code checkCallerIsSystem()} /
 *       {@code enforceSystemOrSystemUI()}，访客带着自己的包名过去必然抛
 *       {@code SecurityException: Package <guest> is not owned by uid <host>}。</li>
 *   <li><b>toast / zen / policy 一类留在真实服务上</b>，只把 callingPackage 改写成宿主包名。</li>
 * </ol>
 * <p>把这两类混起来（例如给 zen 接口配 {@code ReplaceCallingPkgMethodHook}）会在
 * {@code enforcePolicyAccess} 上再挂一次，必崩 —— 所以下面每一处都注明了依据。</p>
 *
 * <h3>与旧实现的差异（三处结构性改动）</h3>
 * <ul>
 *   <li><b>不再有 {@code invoke()} 这一层</b>：旧实现靠 {@code java.lang.reflect.Proxy} 在
 *       {@code invoke} 里改 {@code args} 再 {@code method.invoke(base, args)}。native 拦截下
 *       未认领的事务由 native 用调用方的<b>原始 {@code Parcel}</b> 转发，改 {@code args} 无效。
 *       所以「改写后要问真实服务」的那一族改成 {@link RealCallHook}（自己发一次调用），
 *       靠 {@code binder_hook.c} 的同接口重入闸门避免递归。</li>
 *   <li><b>不再写系统单例字段</b>：旧 {@code inject()} 会把同一份 proxy 塞进
 *       {@code NotificationManager.sService} 与 {@code Toast.sService}，还要
 *       {@code replaceSystemService}。这三处全部删除 —— 拦截点在
 *       {@code IPCThreadState::transact} 上，任何持有真实服务对象的调用方（包括 Toast）都会被拦住。</li>
 *   <li><b>截断值按声明返回类型适配</b>：{@code getAutomaticZenRules} 在旧 AIDL 里返回
 *       {@code List<ZenRule>}、在新 AIDL 里返回 {@code ParceledListSlice}；
 *       {@code enqueueTextToast} 在旧 AIDL 里是 {@code void}、在新 AIDL 里返回
 *       {@code boolean}。写死一种都会在另一端把客户端强转打断，所以 {@link FixedHook}
 *       在注册期读 {@link Method#getReturnType()} 现算。</li>
 * </ul>
 *
 * <h3>方法名清单怎么来的</h3>
 * <p>逐条对照 {@code /media/micro/WorkSpace/rec/frameworks/base/core/java/android/app/
 * INotificationManager.aidl}（Android 16）与仓库内 {@code .tmp/nmaosp/INotificationManager16.aidl}。
 * 旧实现里有几条<b>在任何 AIDL 里都不存在</b>的规则（{@code enqueueNotification}、
 * {@code enqueueNotificationWithTagPriority}、{@code getImportance}、{@code enqueueToastEx}、
 * {@code removeEdgeNotification}）—— 那是 {@code NotificationManager} 的公开 Java 方法名或
 * 已下线的旧接口，在 binder 代理时代就从未命中过，属于死规则。这里不再登记；但它们在某些
 * 老 ROM / 厂商 ROM 上确实存在，所以 {@link #put} 用运行期探测：接口声明了才登记，
 * 没声明就跳过（不硬塞一条永不命中的规则）。</p>
 */
public final class NotificationManagerStub {

    private static final String TAG = "NotificationManagerStub";

    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.app.INotificationManager";
    /** {@code Context.NOTIFICATION_SERVICE}。 */
    private static final String SERVICE = "notification";

    private NotificationManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // 这个接口在所有 Android 版本上都存在；解析失败只可能是 boot classpath 异常。
            // 即便如此也只能降级：抛出去会打断 HookManager.init() 后续所有服务。
            Log.w(TAG, DESCRIPTOR + " unavailable; notification hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindStoreHooks(hooks, interfaceClass);
            bindToastAndPolicyHooks(hooks, interfaceClass);
            bindZenHooks(hooks, interfaceClass);
            bindListenerHooks(hooks, interfaceClass);
            bindBadgeAndHistoryHooks(hooks, interfaceClass);
            bindPackageStateHooks(hooks, interfaceClass);

            final int count = hooks.size();
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
            Log.i(TAG, "registered " + count + " INotificationManager hooks");
        } catch (Throwable t) {
            // 注册期异常会打断 HookManager.init() 后续所有服务。通知这一套失败只意味着
            // 「通知 API 退化成按访客身份直接问系统」，必须降级而不是崩掉初始化。
            Log.e(TAG, "unable to register notification hooks", t);
        }
    }

    // ---------------------------------------------------------------- 分组登记

    /**
     * 走服务端存储的一族：渠道 / 分组的全部读写。
     *
     * <p>这些接口在真实服务里都要 {@code checkCallerIsSameApp} / {@code checkCallerIsSystem}，
     * 访客一调必抛；而数据本来就在 {@code BNotificationManagerService} 里，所以直接由存储回答，
     * <b>一条都不许落到真实服务</b>。</p>
     */
    private static void bindStoreHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        // --- enqueue / cancel ---
        // 旧实现里还有 "enqueueNotification" 与 "enqueueNotificationWithTagPriority"：前者是
        // L 之前的接口、后者是厂商私有的老接口，两者都不在任何在售 AIDL 里（死规则），
        // 由 put() 的运行期探测决定是否登记。
        put(hooks, type, "enqueueNotification", new EnqueueHook());
        put(hooks, type, "enqueueNotificationWithTag", new EnqueueHook());
        put(hooks, type, "enqueueNotificationWithTagPriority", new EnqueueHook());
        put(hooks, type, "cancelNotificationWithTag", new CancelWithTagHook());

        // --- create ---
        put(hooks, type, "createNotificationChannels",
                new StoreChannelsHook(NotificationChannel.class));
        put(hooks, type, "createNotificationChannelGroups",
                new StoreChannelsHook(NotificationChannelGroup.class));
        put(hooks, type, "createNotificationChannelsForPackage",
                new StoreChannelsHook(NotificationChannel.class));
        put(hooks, type, "updateNotificationChannelForPackage",
                new StoreChannelsHook(NotificationChannel.class));
        put(hooks, type, "updateNotificationChannelGroupForPackage",
                new StoreChannelsHook(NotificationChannelGroup.class));
        put(hooks, type, "createConversationNotificationChannelForPackage",
                new StoreChannelsHook(NotificationChannel.class));

        // --- get（列表 / 单个 / 按包名 / 计数） ---
        // 渠道列表：getNotificationChannels(callingPkg, targetPkg, userId)
        put(hooks, type, "getNotificationChannels",
                new GetChannelsHook("getNotificationChannels", type, true, false));
        // getNotificationChannelsForPackage(pkg, uid, includeDeleted)
        put(hooks, type, "getNotificationChannelsForPackage",
                new GetChannelsHook("getNotificationChannelsForPackage", type, true, false));
        // 分组列表
        put(hooks, type, "getNotificationChannelGroups",
                new GetChannelsHook("getNotificationChannelGroups", type, true, true));
        put(hooks, type, "getNotificationChannelGroupsForPackage",
                new GetChannelsHook("getNotificationChannelGroupsForPackage", type, true, true));
        // Android 16 起 NotificationManager#getNotificationChannelGroups 走 IpcDataCache，
        // 缓存查询直连 getNotificationChannelGroupsWithoutChannels(访客包名)。这个接口以前没有
        // hook → 带访客包名落到真实服务 → checkCallerIsSameApp 抛 SecurityException，抛在
        // QQ_COMMON 线程（NotificationHandler 初始化）里直接杀掉访客进程。
        put(hooks, type, "getNotificationChannelGroupsWithoutChannels",
                new GetChannelsHook("getNotificationChannelGroupsWithoutChannels", type, true, true));
        // 单条渠道：getNotificationChannel(callingPkg, userId, pkg, channelId)
        put(hooks, type, "getNotificationChannel",
                new GetChannelsHook("getNotificationChannel", type, false, false));
        // getNotificationChannelGroup(String pkg, String groupId)：真实服务里访客的分组根本
        // 不存在（宿主名下的是 @black-group-<userId> 那一套），一律 null。
        put(hooks, type, "getNotificationChannelGroup", new GetChannelGroupHook());
        // getConversationNotificationChannel(callingPkg, userId, pkg, channelId,
        //     returnParent, conversationId)：渠道 id 固定在 args[3]，不是最后一个 String
        // （最后一个是 conversationId）。
        put(hooks, type, "getConversationNotificationChannel", new GetConversationChannelHook());
        // getNotificationChannelForPackage(pkg, uid, channelId, ...)：channelId 在 args[2]。
        put(hooks, type, "getNotificationChannelForPackage", new ChannelByIdHook(2, false));
        // getNotificationChannelGroupForPackage(groupId, pkg, uid)：groupId 在 args[0]。
        put(hooks, type, "getNotificationChannelGroupForPackage", new ChannelByIdHook(0, true));
        // getPopulatedNotificationChannelGroupForPackage(pkg, uid, groupId, ...)：groupId 在 args[2]。
        put(hooks, type, "getPopulatedNotificationChannelGroupForPackage",
                new ChannelByIdHook(2, true));
        for (String name : new String[]{
                "getNumNotificationChannelsForPackage",
                "getDeletedChannelCount",
                "getBlockedChannelCount",
                "onlyHasDefaultChannel"}) {
            put(hooks, type, name, new CountChannelsHook(name, type));
        }

        // --- delete ---
        put(hooks, type, "deleteNotificationChannel", new DeleteChannelHook("deleteNotificationChannel"));
        put(hooks, type, "deleteNotificationChannelGroup",
                new DeleteChannelHook("deleteNotificationChannelGroup"));
    }

    /**
     * 留在真实服务上、只把 callingPackage 换成宿主包名的一族（toast / policy / 应用级开关）。
     */
    private static void bindToastAndPolicyHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        // --- toast：真实服务里是 checkCallerIsSameApp(pkg) ---
        put(hooks, type, "enqueueToast", new RealCallHook("enqueueToast"));
        // 厂商私有（Samsung / LG）的扩展入口：AIDL 里通常没有，运行期探测决定。
        put(hooks, type, "enqueueToastEx", new RealCallHook("enqueueToastEx"));
        put(hooks, type, "cancelToast", new RealCallHook("cancelToast"));
        // Android 12+ 的文本 toast 入口，内部同样是 checkCallerIsSameApp(pkg)。
        put(hooks, type, "enqueueTextToast", new RealCallHook("enqueueTextToast"));

        // --- 通知开关 / 重要性 / 策略的只读查询 ---
        for (String name : new String[]{
                "areNotificationsEnabled",
                "getNotificationPolicy",
                "isNotificationPolicyAccessGranted",
                "isNotificationPolicyAccessGrantedForPackage",
                "getPackageImportance",
                // Android 15+ (promoted notifications)：真实服务里同样是
                // checkCallerIsSameApp(pkg)，访客传自己的包名会抛致命 SecurityException。
                "canBePromoted",
                // 同一类崩溃的其它入口：检查 caller 是否「拥有」该包名。
                "isPackagePaused",
                "areBubblesAllowed",
                "shouldHideSilentStatusIcons",
                "canNotifyAsPackage"}) {
            put(hooks, type, name, new RealCallHook(name));
        }
        // getImportance 是 NotificationManager 的公开 Java 方法名，不是 AIDL 事务名（死规则）；
        // 个别老 ROM 上确实存在同名事务，所以照样登记（不存在就跳过）。
        put(hooks, type, "getImportance", new RealCallHook("getImportance"));

        // --- 写入类：真实服务里是 checkCallerIsSystem()，与包名无关 ---
        put(hooks, type, "setNotificationDelegate", new RealCallHook("setNotificationDelegate"));
        put(hooks, type, "setNotificationPolicyAccessGranted",
                new FixedHook(type, "setNotificationPolicyAccessGranted", null));
        put(hooks, type, "setNotificationPolicyAccessGrantedForUser",
                new FixedHook(type, "setNotificationPolicyAccessGrantedForUser", null));
        put(hooks, type, "setNotificationPolicy", new FixedHook(type, "setNotificationPolicy", null));
        put(hooks, type, "getNotificationDelegate", new RealCallHook("getNotificationDelegate"));

        // getAppActiveNotifications(callingPkg, userId)：包名换宿主、userId 换 0 后问真实服务。
        put(hooks, type, "getAppActiveNotifications", new AppActiveNotificationsHook());
        // cancelAllNotifications(pkg, userId)：只有访客包名走存储，其余原样问真实服务。
        put(hooks, type, "cancelAllNotifications", new CancelAllHook());
    }

    /** 勿扰 / 自动规则：真实服务的守卫是 {@code enforcePolicyAccess}，换包名救不了。 */
    private static void bindZenHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        // enforcePolicyAccess(uid) 先要 MANAGE_NOTIFICATIONS，再查调用者 uid 是否被授权为
        // 「通知策略访问」的 condition provider。这两条访客都拿不到；换包名版本还会额外走
        // checkCallerIsSameApp(pkg)。只能拦成「没有任何规则 / 策略」的空状态。
        put(hooks, type, "getAutomaticZenRules", new FixedHook(type, "getAutomaticZenRules", "EMPTY_COLLECTION"));
        put(hooks, type, "getAutomaticZenRule", new FixedHook(type, "getAutomaticZenRule", null));
        // getAutomaticZenRuleState 返回 int（Condition.State），0 = STATE_UNKNOWN。
        put(hooks, type, "getAutomaticZenRuleState", new FixedHook(type, "getAutomaticZenRuleState", 0));
        put(hooks, type, "addAutomaticZenRule", new FixedHook(type, "addAutomaticZenRule", null));
        put(hooks, type, "updateAutomaticZenRule", new FixedHook(type, "updateAutomaticZenRule", false));
        put(hooks, type, "removeAutomaticZenRule", new FixedHook(type, "removeAutomaticZenRule", false));
        // removeAutomaticZenRules 返回 boolean：给 null 会让客户端自动拆箱 NPE。
        put(hooks, type, "removeAutomaticZenRules", new FixedHook(type, "removeAutomaticZenRules", false));
        put(hooks, type, "setAutomaticZenRuleState", new FixedHook(type, "setAutomaticZenRuleState", null));
        put(hooks, type, "setInterruptionFilter", new FixedHook(type, "setInterruptionFilter", null));
        put(hooks, type, "setZenMode", new FixedHook(type, "setZenMode", null));
        put(hooks, type, "setManualZenRuleDeviceEffects",
                new FixedHook(type, "setManualZenRuleDeviceEffects", null));
        // ZenModeConfig / ZenPolicy 是 @SystemApi，编译期不可见，只能返回 null。
        put(hooks, type, "getZenModeConfig", new FixedHook(type, "getZenModeConfig", null));
        put(hooks, type, "getDefaultZenPolicy", new FixedHook(type, "getDefaultZenPolicy", null));
        put(hooks, type, "matchesCallFilter", new FixedHook(type, "matchesCallFilter", false));
        // isInCall 只在 Android 16 的 AIDL 里；老版本是 NotificationManager 的 Java 方法。
        put(hooks, type, "isInCall", new FixedHook(type, "isInCall", false));
        // 其余「只有 system / sysui / shell 能调」的边角接口。QQ/TIM 这类应用会在启动时成片
        // 探测这些能力，任何一次未捕获的 SecurityException 都会直接杀掉访客进程，
        // 所以统一给类型正确的默认值。
        for (String name : new String[]{
                "hasSentValidMsg",
                "isInInvalidMsgState",
                "hasUserDemotedInvalidMsgApp",
                "hasSentValidBubble",
                "isPermissionFixed",
                "isSystemConditionProviderEnabled",
                "areBubblesEnabled",
                "areChannelsBypassingDnd",
                "setInvalidMsgAppDemoted",
                "allowAssistantAdjustment",
                "disallowAssistantAdjustment",
                "setBubblesAllowed",
                "setNASMigrationDoneAndResetDefault",
                "cleanUpCallersAfter",
                "getEffectsSuppressor",
                "unlockNotificationChannel",
                "unlockAllNotificationChannels",
                "setHideSilentStatusIcons",
                "silenceNotificationSound",
                "notifyConditions"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
        // 只有 system 能调用、返回集合的接口：空集合（调用方普遍直接遍历）。
        for (String name : new String[]{
                "getPackagesBypassingDnd",
                "getRecentBlockedNotificationChannelGroupsForPackage",
                "getConversations",
                "getConversationsForPackage",
                "getNotificationChannelsBypassingDnd",
                "getEnabledNotificationListenerPackages",
                "getEnabledNotificationListeners",
                "getPackagesWithAnyChannels",
                "getAllowedAssistantAdjustments",
                "getAllowedNotificationAssistant",
                "getAllowedNotificationAssistantForUser",
                "getDefaultNotificationAssistant",
                "getRuleInstanceCount"}) {
            put(hooks, type, name, new FixedHook(type, name, "EMPTY_COLLECTION"));
        }
    }

    /**
     * 监听器 / 助理（{@code ComponentName} 参数，换包名救不了）。
     *
     * <p>真实服务里是 {@code checkCallerIsSystemOrSameApp(component.getPackageName())} 或
     * {@code checkCallerIsSystem()}，访客传自己的组件名必然抛
     * {@code Package <guest> is not owned by uid <host>}。访客本来也不可能成为系统的
     * NotificationListener / 助理，所以查询类给安全默认值；注册类（{@code requestBind*}）
     * 会去改宿主的状态，直接当空操作。</p>
     */
    private static void bindListenerHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        // 查询类：换成宿主包名后问真实服务（返回 false 是正确语义）。
        put(hooks, type, "isNotificationListenerAccessGranted", new ReplaceComponentPkgHook("isNotificationListenerAccessGranted"));
        put(hooks, type, "isNotificationAssistantAccessGranted", new ReplaceComponentPkgHook("isNotificationAssistantAccessGranted"));
        put(hooks, type, "isNotificationListenerAccessGrantedForUser", new ReplaceComponentPkgHook("isNotificationListenerAccessGrantedForUser"));

        // 注册类：换包名后虽然能过 same-app 校验，但紧接着会去改宿主的监听器 /
        // 条件提供者状态（setComponentState），访客本来就不该有这种能力 → 空操作。
        for (String name : new String[]{
                "requestBindListener",
                "requestUnbindListener",
                "requestUnbindListenerComponent",
                "requestBindProvider"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
        // set*ForUser 即使换成宿主包名也过不去：服务端还要
        // checkNotificationListenerAccess()（要求 MANAGE_NOTIFICATION_LISTENERS，signature）
        // 或 enforceCallingPermission(INTERACT_ACROSS_USERS)，访客一律没有。
        for (String name : new String[]{
                "setNotificationListenerAccessGranted",
                "setNotificationAssistantAccessGranted",
                "setNotificationListenerAccessGrantedForUser",
                "setNotificationAssistantAccessGrantedForUser"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
        put(hooks, type, "hasEnabledNotificationListener", new FixedHook(type, "hasEnabledNotificationListener", false));
    }

    /** 角标 / 历史记录 / 通知列表。 */
    private static void bindBadgeAndHistoryHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        // 角标 / 重要性锁定：checkCallerIsSystem()，与包名无关。
        put(hooks, type, "canShowBadge", new FixedHook(type, "canShowBadge", true));
        put(hooks, type, "setShowBadge", new FixedHook(type, "setShowBadge", null));
        put(hooks, type, "isImportanceLocked", new FixedHook(type, "isImportanceLocked", false));
        put(hooks, type, "setNotificationsEnabledWithImportanceLockForPackage",
                new SetEnabledHook("setNotificationsEnabledWithImportanceLockForPackage"));

        // ACCESS_NOTIFICATIONS 是 signature|privileged 权限，访客永远拿不到；真实服务会在
        // enforcePermission 阶段抛 SecurityException。返回空数组即可（应用自己发的通知本来
        // 也不在真实 StatusBarManager 的视角里）。
        for (String name : new String[]{
                "getActiveNotifications",
                "getActiveNotificationsWithAttribution",
                "getHistoricalNotifications",
                "getHistoricalNotificationsWithAttribution"}) {
            put(hooks, type, name, new FixedHook(type, name, "EMPTY_ARRAY"));
        }
        put(hooks, type, "getNotificationHistory", new FixedHook(type, "getNotificationHistory", null));

        // void 返回、system-only：拦下来即可，省得把 SecurityException 抛给访客。
        for (String name : new String[]{
                "deleteNotificationHistoryItem",
                "clearData"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
    }

    /** 包级通知开关 / 气泡偏好。 */
    private static void bindPackageStateHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        // areNotificationsEnabledForPackage(pkg, uid)：访客包名走存储，其余问真实服务。
        put(hooks, type, "areNotificationsEnabledForPackage", new AreEnabledHook());
        // setNotificationsEnabledForPackage(pkg, uid, enabled)：真实服务里是
        // enforceSystemOrSystemUI，访客必抛；改名走存储。
        put(hooks, type, "setNotificationsEnabledForPackage",
                new SetEnabledHook("setNotificationsEnabledForPackage"));
        // getBubblePreferenceForPackage(String pkg, int uid)：成对改写包名 + uid。
        put(hooks, type, "getBubblePreferenceForPackage",
                new UidAndPackageHook("getBubblePreferenceForPackage", 0));
    }

    // ---------------------------------------------------------------- 登记辅助

    /**
     * 只在接口<b>确实声明</b>了该方法时登记，并把解析到的 {@link Method} 交给 hook。
     *
     * <p>{@code INotificationManager} 的方法集合在版本间增删频繁（Android 16 删了
     * {@code getImportance}、加了 {@code isInCall} / {@code canBePromoted} …）。硬塞一条
     * 不在接口上的规则不会生效，却会让「登记了多少条」这个数字失去意义；所以这里以运行期
     * 探测为准。</p>
     */
    private static void put(Map<String, BinderMethodHook> hooks, Class<?> type, String name,
                            BinderMethodHook hook) {
        if (find(type, name) == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    private static Method find(Class<?> type, String name) {
        for (Method method : type.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    // ---------------------------------------------------------------- 静态辅助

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

    private static boolean isHostPackage(String packageName) {
        return packageName == null
                || packageName.equals(ProcessCore.getInstance().getHostPackageName());
    }

    private static boolean isGuestPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    /**
     * 从参数里挑出「服务端存储的桶 key」用的访客包名。
     *
     * <p>不能直接用第一个 String：{@code getNotificationChannels(callingPkg, targetPkg, userId)}
     * 的第一个参数是 {@code Context#getOpPackageName()}，已被 {@code ContextFixer} 改成宿主包名，
     * 而服务端 {@code BNotificationManagerService} 是按<b>访客包名</b>分桶的（写入时取调用进程的
     * packageName）。所以优先选「已安装的访客包名」，一个都没有时退回当前访客包名。</p>
     */
    private static String resolveGuestPackage(Object[] args) {
        final String host = ProcessCore.getInstance().getHostPackageName();
        if (args != null) {
            for (Object arg : args) {
                if (!(arg instanceof String)) {
                    continue;
                }
                final String value = (String) arg;
                if (value.isEmpty() || value.equals(host)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    return value;
                }
            }
        }
        final String vPkg = BClient.getVPackageName();
        return vPkg != null ? vPkg : host;
    }

    /** 裸 {@code List} 与 {@code ParceledListSlice} 都还原成 List，其它类型返回 null。 */
    private static List<?> asList(Object arg) {
        if (arg instanceof List) {
            return (List<?>) arg;
        }
        return ParceledListSliceCompat.getList(arg);
    }

    // ================================================================ store-routed

    /**
     * 这些 hook 全部<b>无条件截断</b>（{@link #returnsNullResult()} 恒 true）：它们的答案是
     * 服务端存储给出的，一旦「放行」就会把事务转发给真实服务，那里对访客包名必抛
     * {@code SecurityException}。
     */
    abstract static class StoreHook extends BinderMethodHook {
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** {@code enqueueNotificationWithTag} 一族：jobbing 到服务端存储。 */
    static final class EnqueueHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final int idIndex = firstIndexOf(args, Integer.class);
            final int notificationIndex = firstIndexOf(args, Notification.class);
            if (idIndex < 0 || notificationIndex < 0) {
                // 形态对不上：与其把访客身份转发给真实服务，不如本地丢弃。
                Log.w(TAG, "enqueue: unexpected args shape, drop locally");
                return null;
            }
            final int id = (Integer) args[idIndex];
            final Notification notification = (Notification) args[notificationIndex];
            BNotificationManager.get().enqueueNotificationWithTag(id, null, notification);
            return null;
        }
    }

    /** {@code cancelNotificationWithTag(pkg, opPkg, tag, id, userId)}。 */
    static final class CancelWithTagHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final int idIndex = firstIndexOf(args, Integer.class);
            if (idIndex >= 0) {
                BNotificationManager.get().cancelNotificationWithTag((Integer) args[idIndex], null);
            }
            return null;
        }
    }

    /**
     * 渠道 / 分组的创建与更新。
     *
     * <p>有的接口直接收单个对象，有的收集合；集合在 Android 11+ 是
     * {@code ParceledListSlice} 而不是裸 {@code List} —— 两种形态都要处理，否则整个循环
     * 一次都不会进，渠道创建被静默丢弃。</p>
     */
    static final class StoreChannelsHook extends StoreHook {
        private final Class<?> itemType;

        StoreChannelsHook(Class<?> itemType) {
            this.itemType = itemType;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return null;
            }
            for (Object arg : args) {
                if (itemType.isInstance(arg)) {
                    store(arg);
                    continue;
                }
                final List<?> items = asList(arg);
                if (items == null) {
                    continue;
                }
                for (Object item : items) {
                    if (item != null && itemType.isInstance(item)) {
                        store(item);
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
    }

    /**
     * 渠道 / 分组列表查询（{@code byPackage}）或单条查询（按 id）。
     *
     * <p>列表查询要按 AIDL 声明决定返回形态：旧版本声明是裸 {@code List}，Android 11+ 是
     * {@code ParceledListSlice}；写错格式客户端会从 reply 里读错位（例如
     * {@code NotificationManager$2.apply} 直接把它强转成切片）。</p>
     *
     * <p>{@link BinderMethodHook#beforeHook} 只拿到 {@code args}、拿不到 {@link Method}，
     * 所以「要不要切片」在<b>注册期</b>从 {@link Method#getReturnType()} 算好，
     * 由 {@link #needsSlice} 记住。切片<b>每次调用现造</b>：{@link ParceledListSliceCompat#create}
     * 在老 ROM 上可能抛异常，而 hook 实例是注册期一次性建好的，那时一抛会把整张表带走。</p>
     */
    static final class GetChannelsHook extends StoreHook {
        private final String name;
        private final boolean byPackage;
        /** 分组查询还是渠道查询（决定走存储的哪个桶）。 */
        private final boolean group;
        /** 声明返回 {@code ParceledListSlice} 时必须包一层。 */
        private final boolean needsSlice;

        /**
         * @param name      方法名
         * @param type      接口类（用来读声明返回类型）
         * @param byPackage {@code true} = 列表查询，{@code false} = 按 id 查单条
         * @param group     {@code true} = 分组查询，{@code false} = 渠道查询
         */
        GetChannelsHook(String name, Class<?> type, boolean byPackage, boolean group) {
            this.name = name;
            this.byPackage = byPackage;
            this.group = group;
            final Method method = find(type, name);
            this.needsSlice = method != null
                    && ParceledListSliceCompat.isReturnParceledListSlice(method);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (!byPackage) {
                // getNotificationChannel(callingPkg, userId, pkg, channelId)：按 id 查单条。
                return BNotificationManager.get().getNotificationChannel(lastString(args));
            }
            final String pkg = resolveGuestPackage(args);
            final List<?> list;
            if (group) {
                list = BNotificationManager.get().getNotificationChannelGroups(pkg);
                if (name.endsWith("WithoutChannels")) {
                    // 这个方法约定「只回分组头、不回渠道」，客户端随后会把缓存里的渠道按
                    // groupId 挂回来。带渠道返回会让 getGroupsWithChannels 挂两遍，出现重复条目。
                    stripChannels(list);
                }
            } else {
                list = BNotificationManager.get().getNotificationChannels(pkg);
            }
            if (!needsSlice) {
                // 旧 ROM 的 AIDL 声明是裸 List：服务端存储没数据时给空列表而不是 null，
                // 调用方普遍直接 for 遍历（NotificationManager 的 apply 系列）。
                return list == null ? new ArrayList<>() : list;
            }
            try {
                return ParceledListSliceCompat.create(list == null ? new ArrayList<>() : list);
            } catch (Throwable t) {
                Log.w(TAG, "cannot build a ParceledListSlice for channels, replying null", t);
                return null;
            }
        }

        /**
         * 清空每个分组里的渠道，实现 {@code getNotificationChannelGroupsWithoutChannels} 的语义。
         *
         * <p>服务端存储里分组是带渠道的（{@code handleNotificationGroup} 会把子渠道一起写进去），
         * 而 Android 16 的 {@code NotificationManager} 拿到分组头之后会自己按 groupId 把渠道从
         * 渠道缓存挂回去，所以这里只回分组头即可。走 binder 拿回来的是反序列化副本，直接改
         * 不会污染服务端数据。{@code setChannels} 是 @hide，用 mirror 字段取内部 List 再 clear。</p>
         */
        private static void stripChannels(List<?> groups) {
            if (groups == null
                    || mirror.android.app.NotificationChannelGroup.mChannels == null) {
                return;
            }
            for (Object group : groups) {
                if (!(group instanceof NotificationChannelGroup)) {
                    continue;
                }
                try {
                    final List<NotificationChannel> channels =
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

    /** {@code getNotificationChannelGroup(String pkg, String groupId)}。 */
    static final class GetChannelGroupHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final String groupId = lastString(args);
            if (groupId == null) {
                return null;
            }
            final List<NotificationChannelGroup> groups =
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

    /** {@code getConversationNotificationChannel(...)}：退化成普通渠道查询。 */
    static final class GetConversationChannelHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            // 参数顺序固定为 (callingPkg, userId, pkg, channelId, returnParent, conversationId)，
            // 只有 index 3 是渠道 id；不能简单取最后一个 String，那是 conversationId。
            final String channelId = args != null && args.length > 3 && args[3] instanceof String
                    ? (String) args[3] : null;
            return BNotificationManager.get().getNotificationChannel(channelId);
        }
    }

    /** 按 id 从服务端存储里查单个渠道 / 分组。 */
    static final class ChannelByIdHook extends StoreHook {
        private final int index;
        private final boolean group;

        ChannelByIdHook(int index, boolean group) {
            this.index = index;
            this.group = group;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length <= index || !(args[index] instanceof String)) {
                return null;
            }
            final String id = (String) args[index];
            if (!group) {
                return BNotificationManager.get().getNotificationChannel(id);
            }
            final List<NotificationChannelGroup> groups =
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
     * 渠道计数：按服务端存储里的实际数量回答。
     *
     * <p>真实服务里这几个都要 system 身份（{@code checkCallerIsSystem}），访客必抛。返回类型
     * 在版本间有 boolean / int 两种（{@code onlyHasDefaultChannel} 是 boolean），所以注册期把
     * 「要不要按布尔回答」算好。</p>
     */
    static final class CountChannelsHook extends StoreHook {
        private final String name;
        /** 声明返回 {@code boolean}（只有 {@code onlyHasDefaultChannel} 是）。 */
        private final boolean booleanResult;

        CountChannelsHook(String name, Class<?> type) {
            this.name = name;
            final Method method = find(type, name);
            this.booleanResult = method != null && method.getReturnType() == boolean.class;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            int count = 0;
            if ("getNumNotificationChannelsForPackage".equals(name)
                    || "onlyHasDefaultChannel".equals(name)) {
                final List<NotificationChannel> channels =
                        BNotificationManager.get().getNotificationChannels(resolveGuestPackage(args));
                count = channels != null ? channels.size() : 0;
            }
            // 服务端存储没有「已删除 / 被屏蔽」这两个维度，按 0 回答即可。
            // onlyHasDefaultChannel 的语义是「没有默认渠道之外的东西」。
            if (booleanResult) {
                return count == 0;
            }
            return count;
        }
    }

    /** 渠道 / 分组删除。 */
    static final class DeleteChannelHook extends StoreHook {
        private final String name;

        DeleteChannelHook(String name) {
            this.name = name;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final String id = lastString(args);
            if ("deleteNotificationChannelGroup".equals(name)) {
                BNotificationManager.get().deleteNotificationChannelGroup(id);
            } else {
                BNotificationManager.get().deleteNotificationChannel(id);
            }
            return null;
        }
    }

    // ================================================================ real-service

    /**
     * 改 callingPackage 后自己问一次真实服务。
     *
     * <p>不能像旧实现那样「改 {@code args} 然后放行」：native 转发送出的是调用方的原始
     * {@code Parcel}，这里的 {@code args} 只是解码副本。所以由本 hook 自己发这次调用 ——
     * {@code binder_hook.c} 对「同一描述符已在本线程处理中」的嵌套调用会直通系统服务，
     * 因此不会递归。</p>
     *
     * <p>恒定 {@link #returnsNullResult()}：真实调用可能返回 null（{@code void} 方法、
     * 或真实服务没有该对象），而「已经问过真实服务」本身就必须算截断 —— 否则会被判成
     * 「不拦截」，把<b>未改写</b>的原始参数再转发一遍，改写白做。</p>
     */
    static final class RealCallHook extends BinderMethodHook {
        private final String method;

        RealCallHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null) {
                return NativeCalls.callQuietly(SERVICE, method);
            }
            replaceFirstInstalledPackage(args);
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void 方法必须截断；非 void 方法在真实调用失败（callQuietly 吞成 null）时也必须
            // 截断 —— 否则原始访客身份的事务会被转发出去。
            return true;
        }

        /** 把第一个「装着的」包名换成宿主包名（{@code replaceFirstAppPkg} 的语义）。 */
        private static void replaceFirstInstalledPackage(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (!(args[i] instanceof String)) {
                    continue;
                }
                final String value = (String) args[i];
                if (isGuestPackage(value)) {
                    args[i] = ProcessCore.getInstance().getHostPackageName();
                    return;
                }
            }
        }
    }

    /** {@code getAppActiveNotifications(callingPkg, userId)}：包名换宿主、userId 换 0。 */
    static final class AppActiveNotificationsHook extends BinderMethodHook {
        private static final String METHOD = "getAppActiveNotifications";

        @Override
        protected Object beforeHook(Object[] args) {
            final Object[] rewritten = args == null ? new Object[2] : args.clone();
            if (rewritten.length > 0) {
                rewritten[0] = ProcessCore.getInstance().getHostPackageName();
            }
            if (rewritten.length > 1) {
                rewritten[1] = 0;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, rewritten);
        }

        @Override
        protected boolean returnsNullResult() {
            // 声明返回 ParceledListSlice：null 时也必须截断，否则原始访客包名会被转发。
            return true;
        }
    }

    /** {@code cancelAllNotifications(pkg, userId)}：访客包名走存储，其余问真实服务。 */
    static final class CancelAllHook extends BinderMethodHook {
        private static final String METHOD = "cancelAllNotifications";

        @Override
        protected Object beforeHook(Object[] args) {
            final String pkg = firstString(args);
            if (isGuestPackage(pkg)) {
                BNotificationManager.get().cancelAllNotification(pkg);
                return null;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void 方法：存储分支与真实服务分支都没有返回值，必须截断。
            return true;
        }
    }

    /** {@code areNotificationsEnabledForPackage(pkg, uid)}。 */
    static final class AreEnabledHook extends BinderMethodHook {
        private static final String METHOD = "areNotificationsEnabledForPackage";

        @Override
        protected Object beforeHook(Object[] args) {
            final String pkg = firstString(args);
            if (pkg == null || isHostPackage(pkg)) {
                return NativeCalls.callQuietly(SERVICE, METHOD, args);
            }
            return BNotificationManager.get().areNotificationsEnabledForPackage(pkg);
        }

        @Override
        protected boolean returnsNullResult() {
            // 真实服务分支可能被 callQuietly 吞成 null；不截断会转发访客包名。
            // dispatch 会按声明返回类型把 null 写成 false，语义安全。
            return true;
        }
    }

    /** {@code setNotificationsEnabledForPackage(pkg, uid, enabled)} 及其别名。 */
    static final class SetEnabledHook extends BinderMethodHook {
        private final String method;

        SetEnabledHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final String pkg = firstString(args);
            final int enableIndex = firstIndexOf(args, Boolean.class);
            if (pkg == null || enableIndex < 0 || isHostPackage(pkg)) {
                return NativeCalls.callQuietly(SERVICE, method, args);
            }
            BNotificationManager.get()
                    .setNotificationsEnabledForPackage(pkg, (Boolean) args[enableIndex]);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // void 方法：存储分支与真实服务分支都必须截断。
            return true;
        }
    }

    /** {@code getBubblePreferenceForPackage(String pkg, int uid)}：成对改写包名 + uid。 */
    static final class UidAndPackageHook extends BinderMethodHook {
        private final String method;
        private final int pkgIndex;

        UidAndPackageHook(String method, int pkgIndex) {
            this.method = method;
            this.pkgIndex = pkgIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && pkgIndex >= 0 && pkgIndex < args.length) {
                args[pkgIndex] = ProcessCore.getInstance().getHostPackageName();
                final int uidIndex = pkgIndex - 1;
                if (uidIndex >= 0 && args[uidIndex] instanceof Integer) {
                    args[uidIndex] = android.os.Process.myUid();
                }
            }
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // 声明返回 int；真实调用失败时 null 会被 dispatch 写成 0，
            // 但必须截断，不能转发访客身份。
            return true;
        }
    }

    /**
     * 把参数里的 {@link ComponentName} 的包名换成宿主包名后问真实服务。
     *
     * <p>监听器 / 条件提供者那一族都是
     * {@code checkCallerIsSystemOrSameApp(component.getPackageName())}；访客传自己的组件名必然抛
     * {@code Package <guest> is not owned by uid <host>}。访客也不可能真被系统绑定成监听器，
     * 所以换成宿主包名后继续调用即可：查询类返回 false 是正确语义。</p>
     */
    static final class ReplaceComponentPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceComponentPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                final String hostPkg = ProcessCore.getInstance().getHostPackageName();
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof ComponentName) {
                        final ComponentName component = (ComponentName) args[i];
                        args[i] = new ComponentName(hostPkg, component.getClassName());
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // 声明返回 boolean：真实调用失败时 null 会被 dispatch 写成 false
            // （= 「没有权限」，正是想要的语义），但必须截断以免转发访客组件名。
            return true;
        }
    }

    // ================================================================ 固定结果

    /**
     * 直接返回指定结果的兜底 hook，用于「只有 system 能调用、访客永远不可能成功」的接口。
     *
     * <p>这些接口在真实服务里是 {@code checkCallerIsSystem()} /
     * {@code enforceSystemOrSystemUI(...)}，与包名无关，换包名也过不去；把它们拦下来返回一个
     * <b>类型正确</b>的默认值，既不会把 SecurityException 抛给访客（对 QQ/TIM 这类在启动路径上
     * 探测通知策略的应用来说，一次未捕获的 SecurityException 就是进程崩溃），也不会改变任何
     * 真实状态。</p>
     *
     * <p>值在<b>注册期</b>按 {@link Method#getReturnType()} 定型，理由见类注释：
     * 同一个语义（「空集合」）在旧 AIDL 是 {@code List}、在新 AIDL 是
     * {@code ParceledListSlice}，写死一种会在另一端把客户端强转打断。</p>
     */
    static final class FixedHook extends BinderMethodHook {

        /** 声明返回切片时每次现造；{@code null} 表示不需要现造。 */
        private final boolean slice;
        private final List<Object> emptyList;
        private final Object value;

        /**
         * @param type  接口类（用来解析 {@code name} 的声明返回类型）
         * @param name  方法名
         * @param value 期望值；特殊串 {@code "EMPTY_COLLECTION"} / {@code "EMPTY_ARRAY"}
         *              表示「按声明类型给空集合 / 空数组」
         */
        FixedHook(Class<?> type, String name, Object value) {
            final Method method = find(type, name);
            final Class<?> returnType = method == null ? void.class : method.getReturnType();
            this.slice = method != null
                    && ParceledListSliceCompat.isReturnParceledListSlice(method);
            if ("EMPTY_COLLECTION".equals(value)) {
                this.emptyList = new ArrayList<>();
                this.value = slice ? null : emptyListFor(returnType);
            } else if ("EMPTY_ARRAY".equals(value)) {
                this.emptyList = Collections.emptyList();
                this.value = emptyArrayFor(returnType);
            } else {
                this.emptyList = Collections.emptyList();
                this.value = coerce(value, returnType);
            }
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (!slice) {
                return value;
            }
            // 空切片<b>每次调用现造</b>：{@link ParceledListSliceCompat#create} 在构造器解析不到
            // 的老 ROM 上会抛异常，而 hook 实例是注册期一次性建好的 —— 那时一抛会把整张表带走。
            try {
                return ParceledListSliceCompat.create(emptyList);
            } catch (Throwable t) {
                Log.w(TAG, "cannot build an empty ParceledListSlice, replying null", t);
                return null;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            // void / 引用类型 / 「正确答案就是 null」/ 切片造不出来：都必须截断，
            // 否则会被判成不拦截并转发给真实服务，那里对访客必抛 SecurityException。
            return true;
        }

        /**
         * 把「语义期望值」调整成与声明返回类型相容的值。
         *
         * <p>例如 {@code canShowBadge} 期望 true，但某个 ROM 上它可能被声明成 int —— 那时
         * 返回 Boolean 会在 {@code writeReturnValue} 里被转成 1（语义仍是「有角标」），
         * 而这里显式转一次更清楚。</p>
         */
        private static Object coerce(Object value, Class<?> type) {
            if (value == null) {
                return null;
            }
            if (type == void.class) {
                return null;
            }
            if (type == boolean.class || type == Boolean.class) {
                if (value instanceof Boolean) {
                    return value;
                }
                return value instanceof Number && ((Number) value).intValue() != 0;
            }
            if (type == int.class || type == Integer.class) {
                if (value instanceof Boolean) {
                    return ((Boolean) value) ? 1 : 0;
                }
                return value instanceof Number ? ((Number) value).intValue() : 0;
            }
            if (type == String.class) {
                return value instanceof String ? value : null;
            }
            // 引用类型（ComponentName / AutomaticZenRule / Bundle / StatusBarNotification …）：
            // null 就是「没有」，与旧实现一致。
            return value instanceof String ? null : value;
        }

        private static Object emptyListFor(Class<?> type) {
            if (type == null || type == void.class) {
                return null;
            }
            if (type == int.class || type == Integer.class) {
                // getRuleInstanceCount 一类：声明是 int，语义「没有」= 0。
                return 0;
            }
            if (type == boolean.class || type == Boolean.class) {
                return Boolean.FALSE;
            }
            if (List.class.isAssignableFrom(type)) {
                return Collections.emptyList();
            }
            // 引用类型（切片 / ComponentName / AutomaticZenRule）：null 就是「没有」。
            return null;
        }

        private static Object emptyArrayFor(Class<?> type) {
            if (type != null && type.isArray()) {
                return java.lang.reflect.Array.newInstance(type.getComponentType(), 0);
            }
            if (type == boolean.class || type == Boolean.class) {
                return Boolean.FALSE;
            }
            return null;
        }
    }
}
