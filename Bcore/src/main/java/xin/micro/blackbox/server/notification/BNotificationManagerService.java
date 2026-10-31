package xin.micro.blackbox.server.notification;

import android.annotation.SuppressLint;
import android.annotation.TargetApi;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.app.NotificationManager;
import android.content.Context;
import android.os.Binder;
import android.os.Build;
import android.os.RemoteException;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ProcessRecord;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by BlackBox on 2022/3/15.
 *
 * <p>通知的"虚拟 ↔ 真实"映射靠给 channel/group id 加后缀 {@link #CHANNEL_BLACK} /
 * {@link #GROUP_BLACK} 实现，映射表按 {@code packageName + userId} 分桶存在
 * {@link NotificationRecord} 里。本次整理：</p>
 * <ul>
 *     <li>8 个 binder 方法里重复的"取调用方进程，取不到就返回"收敛成
 *     {@link #getCallingProcessOrNull()}；</li>
 *     <li>记录桶与禁用名单原先分别用 {@code "-"} 和 {@code ":"} 拼 key，统一走
 *     {@link #getPackageUserKey(String, int)}，避免同一个包在两个集合里 key 形态不一致；</li>
 *     <li>还原真实 id 用 {@code String.split}（正则），换成 {@code indexOf/substring}；</li>
 *     <li>{@link #deletePackageNotification(String, int)} 遍历三个集合并调用系统 API 时不再裸奔，
 *     在锁内取快照、锁外调用。</li>
 * </ul>
 */
public class BNotificationManagerService extends IBNotificationManagerService.Stub implements ISystemService {
    private final static BNotificationManagerService sService = new BNotificationManagerService();
    public static final String CHANNEL_BLACK = "@black-";
    public static final String GROUP_BLACK = "@black-group-";

    private final Map<String, NotificationRecord> mNotificationRecords = new HashMap<>();
    private final Set<String> mDisables = new HashSet<>();

    private final NotificationManager mRealNotificationManager =
            (NotificationManager) ProcessCore.getInstance().getContext().getSystemService(Context.NOTIFICATION_SERVICE);

    public static BNotificationManagerService get() {
        return sService;
    }

    @Override
    public void systemReady() {
        // 只是为了让宿主渠道在服务就绪时创建出来，引用本身没有其它用途。
        NotificationChannelManager.get();
    }

    /**
     * 所有按包/用户分桶的集合共用的 key。原来是 {@code mNotificationRecords} 用 "-"、
     * {@code mDisables} 用 ":"，同一个包在两处是不同的字符串，排查与清理都很别扭。
     */
    private static String getPackageUserKey(String packageName, int userId) {
        return packageName + "#" + userId;
    }

    /**
     * 通知类 binder 调用的调用方进程；取不到（进程已死/未注册）时返回 null，调用方直接返回默认值。
     */
    private ProcessRecord getCallingProcessOrNull() {
        return BProcessManager.get().findProcessByPid(Binder.getCallingPid());
    }

    private NotificationRecord getNotificationRecord(String packageName, int userId) {
        String key = getPackageUserKey(packageName, userId);
        synchronized (mNotificationRecords) {
            NotificationRecord notificationRecord = mNotificationRecords.get(key);
            if (notificationRecord == null) {
                notificationRecord = new NotificationRecord();
                mNotificationRecords.put(key, notificationRecord);
            }
            return notificationRecord;
        }
    }

    private void removeNotificationRecord(String packageName, int userId) {
        synchronized (mNotificationRecords) {
            mNotificationRecords.remove(getPackageUserKey(packageName, userId));
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.O)
    public NotificationChannel getNotificationChannel(String channelId, int userId) throws RemoteException {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return null;
        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mNotificationChannels) {
            return notificationRecord.mNotificationChannels.get(channelId);
        }
    }

    @Override
    public List<NotificationChannel> getNotificationChannels(String packageName, int userId) throws RemoteException {
        NotificationRecord notificationRecord = getNotificationRecord(packageName, userId);
        synchronized (notificationRecord.mNotificationChannels) {
            return new ArrayList<>(notificationRecord.mNotificationChannels.values());
        }
    }

    @Override
    public List<NotificationChannelGroup> getNotificationChannelGroups(String packageName, int userId) throws RemoteException {
        NotificationRecord notificationRecord = getNotificationRecord(packageName, userId);
        synchronized (notificationRecord.mNotificationChannelGroups) {
            return new ArrayList<>(notificationRecord.mNotificationChannelGroups.values());
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.O)
    public void createNotificationChannel(NotificationChannel notificationChannel, int userId) {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return;
        handleNotificationChannel(notificationChannel, userId);
        mRealNotificationManager.createNotificationChannel(notificationChannel);

        resetNotificationChannel(notificationChannel);
        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mNotificationChannels) {
            notificationRecord.mNotificationChannels.put(notificationChannel.getId(), notificationChannel);
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.O)
    public void deleteNotificationChannel(String channelId, int userId) {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return;
        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mNotificationChannels) {
            NotificationChannel remove = notificationRecord.mNotificationChannels.remove(channelId);
            if (remove != null) {
                String blackChannelId = getBlackChannelId(remove.getId(), userId);
                mRealNotificationManager.deleteNotificationChannel(blackChannelId);
            }
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.O)
    public void createNotificationChannelGroup(NotificationChannelGroup notificationChannelGroup, int userId) {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return;
        handleNotificationGroup(notificationChannelGroup, userId);
        mRealNotificationManager.createNotificationChannelGroup(notificationChannelGroup);

        resetNotificationGroup(notificationChannelGroup);
        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mNotificationChannelGroups) {
            notificationRecord.mNotificationChannelGroups.put(notificationChannelGroup.getId(), notificationChannelGroup);
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.O)
    public void deleteNotificationChannelGroup(String groupId, int userId) {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return;
        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mNotificationChannelGroups) {
            NotificationChannelGroup remove = notificationRecord.mNotificationChannelGroups.remove(groupId);
            if (remove != null) {
                String blackGroupId = getBlackGroupId(remove.getId(), userId);
                mRealNotificationManager.deleteNotificationChannelGroup(blackGroupId);
            }
        }
    }

    @Override
    public void enqueueNotificationWithTag(int id, String tag, Notification notification, int userId) {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return;
        int notificationId = getNotificationId(userId, id, processByPid.getPackageName());

        if (BuildCompat.isOreo()) {
            // channel
            String channelId = mirror.android.app.NotificationO.mChannelId.get(notification);
            if (channelId != null) {
                String blackChannelId = getBlackChannelId(channelId, userId);
                mirror.android.app.NotificationO.mChannelId.set(notification, blackChannelId);
            }
            // group
            String groupKey = mirror.android.app.NotificationO.mGroupKey.get(notification);
            if (groupKey != null) {
                String blackGroupId = getBlackGroupId(groupKey, userId);
                mirror.android.app.NotificationO.mGroupKey.set(notification, blackGroupId);
            }
        }
        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mIds) {
            notificationRecord.mIds.add(notificationId);
        }
        mRealNotificationManager.notify(notificationId, notification);
    }

    @Override
    public void cancelNotificationWithTag(int id, String tag, int userId) throws RemoteException {
        ProcessRecord processByPid = getCallingProcessOrNull();
        if (processByPid == null)
            return;
        int notificationId = getNotificationId(userId, id, processByPid.getPackageName());
        mRealNotificationManager.cancel(notificationId);

        NotificationRecord notificationRecord = getNotificationRecord(processByPid.getPackageName(), userId);
        synchronized (notificationRecord.mIds) {
            notificationRecord.mIds.remove(notificationId);
        }
    }

    @Override
    public boolean areNotificationsEnabledForPackage(String packageName, int userId) {
        synchronized (mDisables) {
            return !mDisables.contains(getPackageUserKey(packageName, userId));
        }
    }

    @Override
    public void setNotificationsEnabledForPackage(String packageName, boolean enable, int userId) {
        String key = getPackageUserKey(packageName, userId);
        synchronized (mDisables) {
            if (enable) {
                mDisables.remove(key);
            } else {
                mDisables.add(key);
            }
        }
    }

    @Override
    public void cancelAllNotification(String packageName, int userId) {
        NotificationRecord notificationRecord = getNotificationRecord(packageName, userId);
        List<Integer> ids;
        synchronized (notificationRecord.mIds) {
            ids = new ArrayList<>(notificationRecord.mIds);
            notificationRecord.mIds.clear();
        }
        for (Integer id : ids) {
            mRealNotificationManager.cancel(id);
        }
    }

    @TargetApi(Build.VERSION_CODES.O)
    private void handleNotificationChannel(NotificationChannel notificationChannel, int userId) {
        String channelId = mirror.android.app.NotificationChannel.mId.get(notificationChannel);
        String blackChannelId = getBlackChannelId(channelId, userId);
        mirror.android.app.NotificationChannel.mId.set(notificationChannel, blackChannelId);

        notificationChannel.setGroup(getBlackGroupId(notificationChannel.getGroup(), userId));
    }

    private void resetNotificationChannel(NotificationChannel notificationChannel) {
        String channelId = mirror.android.app.NotificationChannel.mId.get(notificationChannel);
        String realChannelId = getRealChannelId(channelId);
        mirror.android.app.NotificationChannel.mId.set(notificationChannel, realChannelId);
    }

    private void handleNotificationGroup(NotificationChannelGroup notificationChannelGroup, int userId) {
        String groupId = mirror.android.app.NotificationChannelGroup.mId.get(notificationChannelGroup);
        String blackGroupId = getBlackGroupId(groupId, userId);
        mirror.android.app.NotificationChannelGroup.mId.set(notificationChannelGroup, blackGroupId);

        List<NotificationChannel> notificationChannels = mirror.android.app.NotificationChannelGroup.mChannels.get(notificationChannelGroup);
        if (notificationChannels != null) {
            for (NotificationChannel notificationChannel : notificationChannels) {
                createNotificationChannel(notificationChannel, userId);
            }
        }
    }

    private void resetNotificationGroup(NotificationChannelGroup notificationChannelGroup) {
        String groupId = mirror.android.app.NotificationChannelGroup.mId.get(notificationChannelGroup);
        String realGroupId = getRealGroupId(groupId);
        mirror.android.app.NotificationChannelGroup.mId.set(notificationChannelGroup, realGroupId);

        List<NotificationChannel> notificationChannels = mirror.android.app.NotificationChannelGroup.mChannels.get(notificationChannelGroup);
        if (notificationChannels != null) {
            for (NotificationChannel notificationChannel : notificationChannels) {
                resetNotificationChannel(notificationChannel);
            }
        }
    }

    @SuppressLint("NewApi")
    public void deletePackageNotification(String packageName, int userId) {
        NotificationRecord notificationRecord = getNotificationRecord(packageName, userId);
        // 先在各自锁内取快照，再锁外调用系统 API —— 原来三个集合都是裸遍历，
        // 与 binder 线程上的 create/delete 并发会抛 ConcurrentModificationException。
        List<NotificationChannelGroup> groups;
        synchronized (notificationRecord.mNotificationChannelGroups) {
            groups = new ArrayList<>(notificationRecord.mNotificationChannelGroups.values());
        }
        List<NotificationChannel> channels;
        synchronized (notificationRecord.mNotificationChannels) {
            channels = new ArrayList<>(notificationRecord.mNotificationChannels.values());
        }
        List<Integer> ids;
        synchronized (notificationRecord.mIds) {
            ids = new ArrayList<>(notificationRecord.mIds);
        }

        if (BuildCompat.isOreo()) {
            for (NotificationChannelGroup value : groups) {
                mRealNotificationManager.deleteNotificationChannelGroup(getBlackGroupId(value.getId(), userId));
            }
            for (NotificationChannel value : channels) {
                mRealNotificationManager.deleteNotificationChannel(getBlackChannelId(value.getId(), userId));
            }
        }
        for (Integer id : ids) {
            mRealNotificationManager.cancel(id);
        }
        removeNotificationRecord(packageName, userId);
    }

    private String getBlackChannelId(String channelId, int userId) {
        if (channelId == null || channelId.contains(CHANNEL_BLACK)) {
            return channelId;
        }
        return channelId + CHANNEL_BLACK + userId;
    }

    private String getRealChannelId(String channelId) {
        return getRealId(channelId, CHANNEL_BLACK);
    }

    private String getBlackGroupId(String groupId, int userId) {
        if (groupId == null || groupId.contains(GROUP_BLACK))
            return groupId;
        return groupId + GROUP_BLACK + userId;
    }

    private String getRealGroupId(String groupId) {
        return getRealId(groupId, GROUP_BLACK);
    }

    /**
     * 去掉后缀还原原始 id。后缀位置固定，所以用 {@code indexOf + substring} 而不是
     * {@code split}：后者按正则切分，id 里出现正则元字符时会切错，而且每次都编译 Pattern。
     */
    private static String getRealId(String id, String suffix) {
        if (id == null) {
            return null;
        }
        int index = id.indexOf(suffix);
        return index < 0 ? id : id.substring(0, index);
    }

    public static int getNotificationId(int userId, int notificationId, String packageName) {
        return (packageName + userId + notificationId).hashCode();
    }
}
