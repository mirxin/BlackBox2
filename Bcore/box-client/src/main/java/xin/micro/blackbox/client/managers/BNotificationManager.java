package xin.micro.blackbox.client.managers;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.server.notification.IBNotificationManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BNotificationManager extends BlackManager<IBNotificationManagerService> {
    private static final BNotificationManager notificationManager = new BNotificationManager();

    public static BNotificationManager get() {
        return notificationManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.NOTIFICATION_MANAGER;
    }

    public NotificationChannel getNotificationChannel(String channelId) {
        return call(s -> s.getNotificationChannel(channelId, BClient.getUserId()), null);
    }

    public List<NotificationChannelGroup> getNotificationChannelGroups(String packageName) {
        return call(s -> s.getNotificationChannelGroups(packageName, BClient.getUserId()), null);
    }

    public void createNotificationChannel(NotificationChannel notificationChannel) {
        run(s -> s.createNotificationChannel(notificationChannel, BClient.getUserId()));
    }

    public void deleteNotificationChannel(String channelId) {
        run(s -> s.deleteNotificationChannel(channelId, BClient.getUserId()));
    }

    public void createNotificationChannelGroup(NotificationChannelGroup notificationChannelGroup) {
        run(s -> s.createNotificationChannelGroup(notificationChannelGroup, BClient.getUserId()));
    }

    public void deleteNotificationChannelGroup(String groupId) {
        run(s -> s.deleteNotificationChannelGroup(groupId, BClient.getUserId()));
    }

    public void enqueueNotificationWithTag(int id, String tag, Notification notification) {
        run(s -> s.enqueueNotificationWithTag(id, tag, notification, BClient.getUserId()));
    }

    public void cancelNotificationWithTag(int id, String tag) {
        run(s -> s.cancelNotificationWithTag(id, tag, BClient.getUserId()));
    }

    public boolean areNotificationsEnabledForPackage(String packageName) {
        return call(s -> s.areNotificationsEnabledForPackage(packageName, BClient.getUserId()), true);
    }

    public void setNotificationsEnabledForPackage(String packageName, boolean enable) {
        run(s -> s.setNotificationsEnabledForPackage(packageName, enable, BClient.getUserId()));
    }

    public void cancelAllNotification(String packageName) {
        run(s -> s.cancelAllNotification(packageName, BClient.getUserId()));
    }

    public List<NotificationChannel> getNotificationChannels(String packageName) {
        return call(s -> s.getNotificationChannels(packageName, BClient.getUserId()), new ArrayList<NotificationChannel>());
    }
}
