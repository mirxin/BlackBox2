package top.niunaijun.blackbox.client.hook.proxies.notification;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.content.Context;
import android.os.Build;
import android.util.Log;

import androidx.annotation.RequiresApi;

import java.lang.reflect.Method;
import java.util.List;

import mirror.android.app.NotificationManager;
import mirror.android.content.pm.ParceledListSlice;
import mirror.android.os.ServiceManager;
import top.niunaijun.blackbox.client.BClient;
import top.niunaijun.blackbox.client.frameworks.BNotificationManager;
import top.niunaijun.blackbox.client.hook.BinderInvocationStub;
import top.niunaijun.blackbox.client.hook.MethodHook;
import top.niunaijun.blackbox.utils.MethodParameterUtils;
import top.niunaijun.blackbox.utils.compat.BuildCompat;
import top.niunaijun.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * Created by Milk on 4/2/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class NewNotificationManagerStub extends BinderInvocationStub {
    private static final String TAG = "NewNotificationManagerStub";

    
    public NewNotificationManagerStub() {
        super(ServiceManager.getService.call(Context.NOTIFICATION_SERVICE));
        Log.d(TAG, "NewNotificationManagerStub created");
    }

    @Override
    protected Object getWho() {
        Log.v(TAG, "getWho() called");
        return NotificationManager.getService.call();
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        Log.i(TAG, "Injecting NotificationManager service proxy");
        replaceSystemService(Context.NOTIFICATION_SERVICE);
        Log.d(TAG, "NotificationManager service injection completed");
    }

    @Override
    public boolean isBadEnv() {
        Log.v(TAG, "isBadEnv() called, returning false");
        return false;
    }

    @Override
    protected void onBindMethod() {
        Log.i(TAG, "onBindMethod() - Registering notification hooks");
        super.onBindMethod();
        
        addMethodHook(new GetNotificationChannel());
        addMethodHook(new GetNotificationChannels());
        addMethodHook(new CancelNotificationWithTag());
        addMethodHook(new EnqueueNotificationWithTag());
        addMethodHook(new CreateNotificationChannels());
        addMethodHook(new DeleteNotificationChannel());
        addMethodHook(new CreateNotificationChannelGroups());
        addMethodHook(new DeleteNotificationChannelGroup());
        addMethodHook(new GetNotificationChannelGroups());
        
        // Log.d(TAG, "Registered " + getMethodHookCount() + " notification hooks");
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        String methodName = method.getName();
        Log.d(TAG, "invoke() - Method: " + methodName);
        
        if (args != null) {
            Log.v(TAG, "Original args count: " + args.length);
            for (int i = 0; i < args.length; i++) {
                Log.v(TAG, "  args[" + i + "]: " + args[i] + " (type: " + 
                      (args[i] != null ? args[i].getClass().getSimpleName() : "null") + ")");
            }
        }
        
        MethodParameterUtils.replaceAllAppPkg(args);
        
        if (args != null) {
            Log.v(TAG, "After package replacement args:");
            for (int i = 0; i < args.length; i++) {
                Log.v(TAG, "  args[" + i + "]: " + args[i]);
            }
        }
        
        Object result = super.invoke(proxy, method, args);
        Log.d(TAG, "invoke() - Method: " + methodName + " completed, result: " + result);
        return result;
    }

    static class GetNotificationChannel extends MethodHook {


        @Override
        protected String getMethodName() {
            return "getNotificationChannel";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "getNotificationChannel hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            Log.v(TAG, "Package replaced in args");
            
            if (args == null || args.length == 0) {
                Log.w(TAG, "No arguments provided");
                return method.invoke(who, args);
            }
            
            String channelId = (String) args[args.length - 1];
            Log.d(TAG, "Channel ID: " + channelId);
            
            NotificationChannel channel = BNotificationManager.get().getNotificationChannel(channelId);
            if (channel != null) {
                Log.i(TAG, "Found virtual notification channel: " + channelId);
                return channel;
            } else {
                Log.d(TAG, "No virtual channel found for ID: " + channelId + ", delegating to system");
                Object result = method.invoke(who, args);
                Log.v(TAG, "System returned: " + result);
                return result;
            }
        }
    }

    static class GetNotificationChannels extends MethodHook {


        @Override
        protected String getMethodName() {
            return "getNotificationChannels";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "getNotificationChannels hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            String packageName = BClient.getVPackageName();
            Log.d(TAG, "Getting channels for virtual package: " + packageName);
            
            List<NotificationChannel> channels = BNotificationManager.get().getNotificationChannels(packageName);
            if (channels != null && !channels.isEmpty()) {
                Log.i(TAG, "Found " + channels.size() + " virtual notification channels");
                for (NotificationChannel channel : channels) {
                    Log.v(TAG, "  Channel: " + channel.getId() + " - " + channel.getName());
                }
                return ParceledListSliceCompat.create(channels);
            } else {
                Log.d(TAG, "No virtual channels found for package: " + packageName + ", delegating to system");
                Object result = method.invoke(who, args);
                if (result != null) {
                    Log.v(TAG, "System returned list with size: " + 
                          ParceledListSlice.getList.call(result).size());
                }
                return result;
            }
        }
    }

    static class CancelNotificationWithTag extends MethodHook {


        @Override
        protected String getMethodName() {
            return "cancelNotificationWithTag";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "cancelNotificationWithTag hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            String tag = getTag(args);
            int id = getId(args);
            
            if (tag != null) {
                Log.i(TAG, "Cancelling notification with tag: " + tag + ", id: " + id);
                BNotificationManager.get().cancelNotificationWithTag(id, tag);
                Log.d(TAG, "Notification cancelled in virtual environment");
                return 0;
            } else {
                Log.w(TAG, "No tag found in arguments, delegating to system");
                Object result = method.invoke(who, args);
                Log.v(TAG, "System returned: " + result);
                return result;
            }
        }

        private String getTag(Object[] args) {
            if (args == null || args.length <= getTagIndex()) {
                Log.w(TAG, "Invalid arguments for getTag");
                return null;
            }
            Object tag = args[getTagIndex()];
            Log.v(TAG, "Raw tag object: " + tag);
            return tag instanceof String ? (String) tag : null;
        }

        private int getId(Object[] args) {
            if (args == null || args.length <= getIdIndex()) {
                Log.w(TAG, "Invalid arguments for getId");
                return -1;
            }
            Object id = args[getIdIndex()];
            Log.v(TAG, "Raw id object: " + id);
            return id instanceof Integer ? (int) id : -1;
        }

        private int getTagIndex() {
            int index = BuildCompat.isR() ? 2 : 1;
            Log.v(TAG, "Tag index for API " + Build.VERSION.SDK_INT + ": " + index);
            return index;
        }

        private int getIdIndex() {
            int index = getTagIndex() + 1;
            Log.v(TAG, "ID index: " + index);
            return index;
        }
    }

    static class EnqueueNotificationWithTag extends MethodHook {


        @Override
        protected String getMethodName() {
            return "enqueueNotificationWithTag";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "enqueueNotificationWithTag hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            String tag = getTag(args);
            int id = getId(args);
            Notification notification = getNotification(args);
            
            Log.d(TAG, "Extracted - Tag: " + tag + ", ID: " + id + ", Notification: " + notification);
            
            if (tag != null && notification != null) {
                Log.i(TAG, "Enqueuing notification with tag: " + tag + ", id: " + id);
                if (notification.getChannelId() != null) {
                    Log.v(TAG, "Notification channel: " + notification.getChannelId());
                }
                BNotificationManager.get().enqueueNotificationWithTag(id, tag, notification);
                Log.d(TAG, "Notification enqueued in virtual environment");
                return 0;
            } else {
                Log.w(TAG, "Missing tag or notification, delegating to system");
                Object result = method.invoke(who, args);
                Log.v(TAG, "System returned: " + result);
                return result;
            }
        }

        private String getTag(Object[] args) {
            if (args != null && args.length > 2 && args[2] instanceof String) {
                String tag = (String) args[2];
                Log.v(TAG, "Found tag at index 2: " + tag);
                return tag;
            }
            Log.v(TAG, "No tag found at index 2");
            return null;
        }

        private int getId(Object[] args) {
            if (args != null && args.length > 3 && args[3] instanceof Integer) {
                int id = (int) args[3];
                Log.v(TAG, "Found ID at index 3: " + id);
                return id;
            }
            Log.v(TAG, "No ID found at index 3");
            return -1;
        }

        private Notification getNotification(Object[] args) {
            if (args == null) {
                Log.v(TAG, "Args is null");
                return null;
            }
            for (int i = 0; i < args.length; i++) {
                Object arg = args[i];
                if (arg instanceof Notification) {
                    Log.v(TAG, "Found Notification at index " + i);
                    return (Notification) arg;
                }
            }
            Log.v(TAG, "No Notification found in args");
            return null;
        }
    }

    @RequiresApi(api = Build.VERSION_CODES.O)
    static class CreateNotificationChannels extends MethodHook {


        @Override
        protected String getMethodName() {
            return "createNotificationChannels";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "createNotificationChannels hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            if (args != null && args.length > 1) {
                Object parceledList = args[1];
                if (parceledList != null) {
                    Log.v(TAG, "Processing ParceledListSlice");
                    List<?> list = ParceledListSlice.getList.call(parceledList);
                    if (list != null && !list.isEmpty()) {
                        Log.i(TAG, "Creating " + list.size() + " notification channels");
                        for (Object o : list) {
                            if (o instanceof NotificationChannel) {
                                NotificationChannel channel = (NotificationChannel) o;
                                Log.v(TAG, "Creating channel: " + channel.getId() + " - " + channel.getName());
                                BNotificationManager.get().createNotificationChannel(channel);
                            }
                        }
                        Log.d(TAG, "All channels created in virtual environment");
                        return 0;
                    } else {
                        Log.w(TAG, "Empty or null channel list");
                    }
                } else {
                    Log.w(TAG, "Null parceledList parameter");
                }
            } else {
                Log.w(TAG, "Invalid arguments");
            }
            
            Log.d(TAG, "Delegating to system");
            Object result = method.invoke(who, args);
            Log.v(TAG, "System returned: " + result);
            return result;
        }
    }

    static class DeleteNotificationChannel extends MethodHook {


        @Override
        protected String getMethodName() {
            return "deleteNotificationChannel";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "deleteNotificationChannel hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            if (args != null && args.length > 1 && args[1] instanceof String) {
                String channelId = (String) args[1];
                Log.i(TAG, "Deleting notification channel: " + channelId);
                BNotificationManager.get().deleteNotificationChannel(channelId);
                Log.d(TAG, "Channel deleted from virtual environment");
                return 0;
            } else {
                Log.w(TAG, "Invalid arguments for deleteNotificationChannel");
                Object result = method.invoke(who, args);
                Log.v(TAG, "System returned: " + result);
                return result;
            }
        }
    }

    @RequiresApi(api = Build.VERSION_CODES.O)
    static class CreateNotificationChannelGroups extends MethodHook {


        @Override
        protected String getMethodName() {
            return "createNotificationChannelGroups";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "createNotificationChannelGroups hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            if (args != null && args.length > 1) {
                Object parceledList = args[1];
                if (parceledList != null) {
                    Log.v(TAG, "Processing ParceledListSlice");
                    List<?> list = ParceledListSlice.getList.call(parceledList);
                    if (list != null && !list.isEmpty()) {
                        Log.i(TAG, "Creating " + list.size() + " notification channel groups");
                        for (Object o : list) {
                            if (o instanceof NotificationChannelGroup) {
                                NotificationChannelGroup group = (NotificationChannelGroup) o;
                                Log.v(TAG, "Creating channel group: " + group.getId() + " - " + group.getName());
                                BNotificationManager.get().createNotificationChannelGroup(group);
                            }
                        }
                        Log.d(TAG, "All channel groups created in virtual environment");
                        return 0;
                    } else {
                        Log.w(TAG, "Empty or null channel group list");
                    }
                } else {
                    Log.w(TAG, "Null parceledList parameter");
                }
            } else {
                Log.w(TAG, "Invalid arguments");
            }
            
            Log.d(TAG, "Delegating to system");
            Object result = method.invoke(who, args);
            Log.v(TAG, "System returned: " + result);
            return result;
        }
    }

    static class DeleteNotificationChannelGroup extends MethodHook {


        @Override
        protected String getMethodName() {
            return "deleteNotificationChannelGroup";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "deleteNotificationChannelGroup hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            if (args != null && args.length > 1 && args[1] instanceof String) {
                String groupId = (String) args[1];
                Log.i(TAG, "Deleting notification channel group: " + groupId);
                BNotificationManager.get().deleteNotificationChannelGroup(groupId);
                Log.d(TAG, "Channel group deleted from virtual environment");
                return 0;
            } else {
                Log.w(TAG, "Invalid arguments for deleteNotificationChannelGroup");
                Object result = method.invoke(who, args);
                Log.v(TAG, "System returned: " + result);
                return result;
            }
        }
    }

    static class GetNotificationChannelGroups extends MethodHook {


        @Override
        protected String getMethodName() {
            return "getNotificationChannelGroups";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Log.d(TAG, "getNotificationChannelGroups hook called");
            
            MethodParameterUtils.replaceLastAppPkg(args);
            
            String packageName = BClient.getVPackageName();
            Log.d(TAG, "Getting channel groups for virtual package: " + packageName);
            
            List<NotificationChannelGroup> groups = BNotificationManager.get().getNotificationChannelGroups(packageName);
            if (groups != null && !groups.isEmpty()) {
                Log.i(TAG, "Found " + groups.size() + " virtual notification channel groups");
                for (NotificationChannelGroup group : groups) {
                    Log.v(TAG, "  Group: " + group.getId() + " - " + group.getName() + 
                          " (channels: " + group.getChannels().size() + ")");
                }
                return ParceledListSliceCompat.create(groups);
            } else {
                Log.d(TAG, "No virtual channel groups found for package: " + packageName + ", delegating to system");
                Object result = method.invoke(who, args);
                if (result != null) {
                    Log.v(TAG, "System returned list with size: " + 
                          ParceledListSlice.getList.call(result).size());
                }
                return result;
            }
        }
    }
}