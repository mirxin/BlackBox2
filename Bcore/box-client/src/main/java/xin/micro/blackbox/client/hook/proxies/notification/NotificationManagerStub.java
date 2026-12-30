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
package xin.micro.blackbox.client.hook.proxies.notification;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.content.ComponentName;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BNotificationManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code INotificationManager} hooks. Channel/group state is served from BlackBox's store
 * (real service rejects guest packages); toast/zen/policy call the real service with the host
 * package name.
 */
public final class NotificationManagerStub {

    private static final String TAG = "NotificationManagerStub";
    private static final String DESCRIPTOR = "android.app.INotificationManager";
    private static final String SERVICE = "notification";

    private NotificationManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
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
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register notification hooks", t);
        }
    }

    // Channel/group reads and writes are answered by the server store; never forward them.
    private static void bindStoreHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        put(hooks, type, "enqueueNotification", new EnqueueHook());
        put(hooks, type, "enqueueNotificationWithTag", new EnqueueHook());
        put(hooks, type, "enqueueNotificationWithTagPriority", new EnqueueHook());
        put(hooks, type, "cancelNotificationWithTag", new CancelWithTagHook());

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

        put(hooks, type, "getNotificationChannels",
                new GetChannelsHook("getNotificationChannels", type, true, false));
        put(hooks, type, "getNotificationChannelsForPackage",
                new GetChannelsHook("getNotificationChannelsForPackage", type, true, false));
        put(hooks, type, "getNotificationChannelGroups",
                new GetChannelsHook("getNotificationChannelGroups", type, true, true));
        put(hooks, type, "getNotificationChannelGroupsForPackage",
                new GetChannelsHook("getNotificationChannelGroupsForPackage", type, true, true));
        // Android 16 IpcDataCache path; forwarding with guest package kills the app process.
        put(hooks, type, "getNotificationChannelGroupsWithoutChannels",
                new GetChannelsHook("getNotificationChannelGroupsWithoutChannels", type, true, true));
        put(hooks, type, "getNotificationChannel",
                new GetChannelsHook("getNotificationChannel", type, false, false));
        put(hooks, type, "getNotificationChannelGroup", new GetChannelGroupHook());
        put(hooks, type, "getConversationNotificationChannel", new GetConversationChannelHook());
        put(hooks, type, "getNotificationChannelForPackage", new ChannelByIdHook(2, false));
        put(hooks, type, "getNotificationChannelGroupForPackage", new ChannelByIdHook(0, true));
        put(hooks, type, "getPopulatedNotificationChannelGroupForPackage",
                new ChannelByIdHook(2, true));
        for (String name : new String[]{
                "getNumNotificationChannelsForPackage",
                "getDeletedChannelCount",
                "getBlockedChannelCount",
                "onlyHasDefaultChannel"}) {
            put(hooks, type, name, new CountChannelsHook(name, type));
        }

        put(hooks, type, "deleteNotificationChannel", new DeleteChannelHook("deleteNotificationChannel"));
        put(hooks, type, "deleteNotificationChannelGroup",
                new DeleteChannelHook("deleteNotificationChannelGroup"));
    }

    // Stays on the real service, rewriting callingPackage to the host package.
    private static void bindToastAndPolicyHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        put(hooks, type, "enqueueToast", new RealCallHook("enqueueToast"));
        put(hooks, type, "enqueueToastEx", new RealCallHook("enqueueToastEx"));
        put(hooks, type, "cancelToast", new RealCallHook("cancelToast"));
        put(hooks, type, "enqueueTextToast", new RealCallHook("enqueueTextToast"));

        for (String name : new String[]{
                "areNotificationsEnabled",
                "getNotificationPolicy",
                "isNotificationPolicyAccessGranted",
                "isNotificationPolicyAccessGrantedForPackage",
                "getPackageImportance",
                "canBePromoted",
                "isPackagePaused",
                "areBubblesAllowed",
                "shouldHideSilentStatusIcons",
                "canNotifyAsPackage"}) {
            put(hooks, type, name, new RealCallHook(name));
        }
        put(hooks, type, "getImportance", new RealCallHook("getImportance"));

        put(hooks, type, "setNotificationDelegate", new RealCallHook("setNotificationDelegate"));
        put(hooks, type, "setNotificationPolicyAccessGranted",
                new FixedHook(type, "setNotificationPolicyAccessGranted", null));
        put(hooks, type, "setNotificationPolicyAccessGrantedForUser",
                new FixedHook(type, "setNotificationPolicyAccessGrantedForUser", null));
        put(hooks, type, "setNotificationPolicy", new FixedHook(type, "setNotificationPolicy", null));
        put(hooks, type, "getNotificationDelegate", new RealCallHook("getNotificationDelegate"));

        put(hooks, type, "getAppActiveNotifications", new AppActiveNotificationsHook());
        put(hooks, type, "cancelAllNotifications", new CancelAllHook());
    }

    // Zen / automatic rules: real guard is enforcePolicyAccess, so return empty state locally.
    private static void bindZenHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        put(hooks, type, "getAutomaticZenRules", new FixedHook(type, "getAutomaticZenRules", "EMPTY_COLLECTION"));
        put(hooks, type, "getAutomaticZenRule", new FixedHook(type, "getAutomaticZenRule", null));
        put(hooks, type, "getAutomaticZenRuleState", new FixedHook(type, "getAutomaticZenRuleState", 0));
        put(hooks, type, "addAutomaticZenRule", new FixedHook(type, "addAutomaticZenRule", null));
        put(hooks, type, "updateAutomaticZenRule", new FixedHook(type, "updateAutomaticZenRule", false));
        put(hooks, type, "removeAutomaticZenRule", new FixedHook(type, "removeAutomaticZenRule", false));
        put(hooks, type, "removeAutomaticZenRules", new FixedHook(type, "removeAutomaticZenRules", false));
        put(hooks, type, "setAutomaticZenRuleState", new FixedHook(type, "setAutomaticZenRuleState", null));
        put(hooks, type, "setInterruptionFilter", new FixedHook(type, "setInterruptionFilter", null));
        put(hooks, type, "setZenMode", new FixedHook(type, "setZenMode", null));
        put(hooks, type, "setManualZenRuleDeviceEffects",
                new FixedHook(type, "setManualZenRuleDeviceEffects", null));
        put(hooks, type, "getZenModeConfig", new FixedHook(type, "getZenModeConfig", null));
        put(hooks, type, "getDefaultZenPolicy", new FixedHook(type, "getDefaultZenPolicy", null));
        put(hooks, type, "matchesCallFilter", new FixedHook(type, "matchesCallFilter", false));
        put(hooks, type, "isInCall", new FixedHook(type, "isInCall", false));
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

    // Listeners / assistants: real service checks caller ownership of the component package.
    private static void bindListenerHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        put(hooks, type, "isNotificationListenerAccessGranted", new ReplaceComponentPkgHook("isNotificationListenerAccessGranted"));
        put(hooks, type, "isNotificationAssistantAccessGranted", new ReplaceComponentPkgHook("isNotificationAssistantAccessGranted"));
        put(hooks, type, "isNotificationListenerAccessGrantedForUser", new ReplaceComponentPkgHook("isNotificationListenerAccessGrantedForUser"));

        for (String name : new String[]{
                "requestBindListener",
                "requestUnbindListener",
                "requestUnbindListenerComponent",
                "requestBindProvider"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
        for (String name : new String[]{
                "setNotificationListenerAccessGranted",
                "setNotificationAssistantAccessGranted",
                "setNotificationListenerAccessGrantedForUser",
                "setNotificationAssistantAccessGrantedForUser"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
        put(hooks, type, "hasEnabledNotificationListener", new FixedHook(type, "hasEnabledNotificationListener", false));
    }

    private static void bindBadgeAndHistoryHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        put(hooks, type, "canShowBadge", new FixedHook(type, "canShowBadge", true));
        put(hooks, type, "setShowBadge", new FixedHook(type, "setShowBadge", null));
        put(hooks, type, "isImportanceLocked", new FixedHook(type, "isImportanceLocked", false));
        put(hooks, type, "setNotificationsEnabledWithImportanceLockForPackage",
                new SetEnabledHook("setNotificationsEnabledWithImportanceLockForPackage"));

        // ACCESS_NOTIFICATIONS is signature|privileged; never granted to guests.
        for (String name : new String[]{
                "getActiveNotifications",
                "getActiveNotificationsWithAttribution",
                "getHistoricalNotifications",
                "getHistoricalNotificationsWithAttribution"}) {
            put(hooks, type, name, new FixedHook(type, name, "EMPTY_ARRAY"));
        }
        put(hooks, type, "getNotificationHistory", new FixedHook(type, "getNotificationHistory", null));

        for (String name : new String[]{
                "deleteNotificationHistoryItem",
                "clearData"}) {
            put(hooks, type, name, new FixedHook(type, name, null));
        }
    }

    private static void bindPackageStateHooks(Map<String, BinderMethodHook> hooks, Class<?> type) {
        put(hooks, type, "areNotificationsEnabledForPackage", new AreEnabledHook());
        put(hooks, type, "setNotificationsEnabledForPackage",
                new SetEnabledHook("setNotificationsEnabledForPackage"));
        put(hooks, type, "getBubblePreferenceForPackage",
                new UidAndPackageHook("getBubblePreferenceForPackage", 0));
    }

    // Method sets differ across ROMs; only register what this interface actually declares.
    private static void put(Map<String, BinderMethodHook> hooks, Class<?> type, String name,
                            BinderMethodHook hook) {
        if (HookUtils.findMethod(type, name) == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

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

    private static boolean isHostPackage(String packageName) {
        return packageName == null
                || packageName.equals(ClientCore.getInstance().getHostPackageName());
    }

    // Store buckets are keyed by guest package; callingPkg in args is the host package.
    private static String resolveGuestPackage(Object[] args) {
        final String host = ClientCore.getInstance().getHostPackageName();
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

    private static List<?> asList(Object arg) {
        if (arg instanceof List) {
            return (List<?>) arg;
        }
        return ParceledListSliceCompat.getList(arg);
    }

    // Store-routed hooks always claim the transaction; forwarding would hit the real service.
    abstract static class StoreHook extends BinderMethodHook {
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class EnqueueHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final int idIndex = firstIndexOf(args, Integer.class);
            final int notificationIndex = firstIndexOf(args, Notification.class);
            if (idIndex < 0 || notificationIndex < 0) {
                // Unexpected shape: drop locally rather than forward guest identity.
                Log.w(TAG, "enqueue: unexpected args shape, drop locally");
                return null;
            }
            final int id = (Integer) args[idIndex];
            final Notification notification = (Notification) args[notificationIndex];
            BNotificationManager.get().enqueueNotificationWithTag(id, null, notification);
            return null;
        }
    }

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

    static final class GetChannelsHook extends StoreHook {
        private final String name;
        private final boolean byPackage;
        private final boolean group;
        // Return shape must match the declared AIDL type: raw List vs ParceledListSlice.
        private final boolean needsSlice;

        GetChannelsHook(String name, Class<?> type, boolean byPackage, boolean group) {
            this.name = name;
            this.byPackage = byPackage;
            this.group = group;
            final Method method = HookUtils.findMethod(type, name);
            this.needsSlice = method != null
                    && ParceledListSliceCompat.isReturnParceledListSlice(method);
        }

        // Groups-without-channels callers re-attach channels by groupId; returning them
        // duplicates entries. setChannels is hidden, so clear the mirror list in place.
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
                    // Mirror field missing on some ROMs; leave channels as-is.
                }
            }
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (!byPackage) {
                return BNotificationManager.get().getNotificationChannel(HookUtils.lastString(args));
            }
            final String pkg = resolveGuestPackage(args);
            final List<?> list;
            if (group) {
                list = BNotificationManager.get().getNotificationChannelGroups(pkg);
                if (name.endsWith("WithoutChannels")) {
                    stripChannels(list);
                }
            } else {
                list = BNotificationManager.get().getNotificationChannels(pkg);
            }
            if (!needsSlice) {
                return list == null ? new ArrayList<>() : list;
            }
            try {
                return ParceledListSliceCompat.create(list == null ? new ArrayList<>() : list);
            } catch (Throwable t) {
                Log.w(TAG, "cannot build a ParceledListSlice for channels, replying null", t);
                return null;
            }
        }
    }

    static final class GetChannelGroupHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final String groupId = HookUtils.lastString(args);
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

    static final class GetConversationChannelHook extends StoreHook {
        @Override
        protected Object beforeHook(Object[] args) {
            // (callingPkg, userId, pkg, channelId, returnParent, conversationId): id at index 3.
            final String channelId = args != null && args.length > 3 && args[3] instanceof String
                    ? (String) args[3] : null;
            return BNotificationManager.get().getNotificationChannel(channelId);
        }
    }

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

    static final class CountChannelsHook extends StoreHook {
        private final String name;
        // onlyHasDefaultChannel is boolean; others are int.
        private final boolean booleanResult;

        CountChannelsHook(String name, Class<?> type) {
            this.name = name;
            final Method method = HookUtils.findMethod(type, name);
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
            // Store has no deleted/blocked dimensions; answer 0.
            if (booleanResult) {
                return count == 0;
            }
            return count;
        }
    }

    static final class DeleteChannelHook extends StoreHook {
        private final String name;

        DeleteChannelHook(String name) {
            this.name = name;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final String id = HookUtils.lastString(args);
            if ("deleteNotificationChannelGroup".equals(name)) {
                BNotificationManager.get().deleteNotificationChannelGroup(id);
            } else {
                BNotificationManager.get().deleteNotificationChannel(id);
            }
            return null;
        }
    }

    // Calls the real service with args rewritten; always claims so original args never forward.
    static final class RealCallHook extends BinderMethodHook {
        private final String method;

        RealCallHook(String method) {
            this.method = method;
        }

        private static void replaceFirstInstalledPackage(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (!(args[i] instanceof String)) {
                    continue;
                }
                final String value = (String) args[i];
                if (HookUtils.isVirtualPackage(value)) {
                    args[i] = ClientCore.getInstance().getHostPackageName();
                    return;
                }
            }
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
            return true;
        }
    }

    static final class AppActiveNotificationsHook extends BinderMethodHook {
        private static final String METHOD = "getAppActiveNotifications";

        @Override
        protected Object beforeHook(Object[] args) {
            final Object[] rewritten = args == null ? new Object[2] : args.clone();
            if (rewritten.length > 0) {
                rewritten[0] = ClientCore.getInstance().getHostPackageName();
            }
            if (rewritten.length > 1) {
                rewritten[1] = 0;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, rewritten);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class CancelAllHook extends BinderMethodHook {
        private static final String METHOD = "cancelAllNotifications";

        @Override
        protected Object beforeHook(Object[] args) {
            final String pkg = firstString(args);
            if (HookUtils.isVirtualPackage(pkg)) {
                BNotificationManager.get().cancelAllNotification(pkg);
                return null;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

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
            return true;
        }
    }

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
            return true;
        }
    }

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
                args[pkgIndex] = ClientCore.getInstance().getHostPackageName();
                final int uidIndex = pkgIndex - 1;
                if (uidIndex >= 0 && args[uidIndex] instanceof Integer) {
                    args[uidIndex] = android.os.Process.myUid();
                }
            }
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // Listener/assistant queries: real service checks ownership of component package.
    static final class ReplaceComponentPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceComponentPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                final String hostPkg = ClientCore.getInstance().getHostPackageName();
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
            return true;
        }
    }

    // Values are typed at registration from the declared AIDL return type: List vs
    // ParceledListSlice, void vs boolean.
    static final class FixedHook extends BinderMethodHook {

        private final boolean slice;
        private final List<Object> emptyList;
        private final Object value;

        FixedHook(Class<?> type, String name, Object value) {
            final Method method = HookUtils.findMethod(type, name);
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
            return value instanceof String ? null : value;
        }

        private static Object emptyListFor(Class<?> type) {
            if (type == null || type == void.class) {
                return null;
            }
            if (type == int.class || type == Integer.class) {
                return 0;
            }
            if (type == boolean.class || type == Boolean.class) {
                return Boolean.FALSE;
            }
            if (List.class.isAssignableFrom(type)) {
                return Collections.emptyList();
            }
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

        @Override
        protected Object beforeHook(Object[] args) {
            if (!slice) {
                return value;
            }
            // Build slices per call; construction can throw on old ROMs.
            try {
                return ParceledListSliceCompat.create(emptyList);
            } catch (Throwable t) {
                Log.w(TAG, "cannot build an empty ParceledListSlice, replying null", t);
                return null;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
