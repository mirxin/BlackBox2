package xin.micro.blackbox.server;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

import androidx.core.app.NotificationCompat;
import androidx.core.app.ServiceCompat;

import xin.micro.blackbox.server.R;
import xin.micro.blackbox.utils.compat.BuildCompat;


/**
 * Created by Milk on 3/2/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>守护进程（运行在 {@code :black} 进程，也就是 BlackBox 服务端进程）本身必须是
 * 一个**真正的前台服务**。否则该进程会落到 cached bucket，被 Android 11+ 的
 * Cached Apps Freezer 冻结，随后所有 guest 客户端对服务端的 binder 调用都会失败：
 *
 * <pre>
 * !!! FAILED BINDER TRANSACTION !!! (parcel size = 688)
 * android.os.DeadObjectException: Transaction failed on small parcel ...
 * libbinder.IPCThreadState: Transaction failed because process frozen.
 * </pre>
 *
 * 这就是 {@code bindService()}/{@code resolveService()} 偶发失败、WebView
 * bindIsolatedService 报错的根因。保证前台状态的两个关键点：
 * <ul>
 *   <li>通知必须合法（有 small icon / 内容），否则 startForeground 会被系统拒绝，
 *       服务被降级回 cached；</li>
 *   <li>不能在 {@link DaemonInnerService} 里把通知 cancel 掉（旧实现这么干，
 *       在 Android 12+ 会把前台服务“变成”普通后台服务）。</li>
 * </ul>
 */
public class DaemonService extends Service {
    public static final String TAG = "DaemonService";

    /** 固定的通知 id，不能复用 startId 之类的动态值，否则取消/更新会错位。 */
    private static final int NOTIFY_ID = 0x0B1A;
    private static final String CHANNEL_SUFFIX = ".blackbox.daemon";

    @Override
    public IBinder onBind(Intent intent) {
        // 非 null 才能让 guest 进程用 BIND_IMPORTANT 绑住本服务，
        // 从而把 :black 进程的 oom_adj 抬到 PERCEPTIBLE，彻底躲开 cached 冻结。
        return KEEP_ALIVE_BINDER;
    }

    private static final IBinder KEEP_ALIVE_BINDER = new android.os.Binder();

    private static volatile boolean keepAliveBound = false;

    private static final ServiceConnection KEEP_ALIVE_CONNECTION = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            // 服务端被杀时系统会回调这里，允许下次重新绑定。
            keepAliveBound = false;
        }
    };

    /**
     * 让当前进程用 {@link Context#BIND_IMPORTANT} 绑住服务端进程。
     *
     * <p>这是前台服务之外的第二条保险：只要还有一个 guest/宿主进程绑着，
     * {@code :black} 的 oom_adj 就会被系统抬到 PERCEPTIBLE，
     * Cached Apps Freezer 就不会冻结它，也就不会出现
     * "Transaction failed because process frozen"。</p>
     */
    public static void keepAlive(Context context) {
        if (context == null || keepAliveBound) {
            return;
        }
        try {
            Intent intent = new Intent(context, DaemonService.class);
            boolean bound = context.bindService(intent, KEEP_ALIVE_CONNECTION,
                    Context.BIND_AUTO_CREATE | Context.BIND_IMPORTANT);
            keepAliveBound = bound;
        } catch (Throwable e) {
            Log.w(TAG, "keepAlive bind failed", e);
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        ensureNotificationChannel();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        // 必须先进入前台：这一步失败则进程会退回 cached bucket 并被冻结，
        // 之后服务端就再也收不到 guest 的 binder 请求了。
        promoteToForeground();
        try {
            startService(new Intent(this, DaemonInnerService.class));
        } catch (Throwable e) {
            Log.w(TAG, "start inner service failed", e);
        }
        return START_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        super.onTaskRemoved(rootIntent);
        // 用户从最近任务划掉宿主时，尽量让引擎活下来。
        try {
            promoteToForeground();
            startService(new Intent(this, DaemonService.class));
        } catch (Throwable e) {
            Log.w(TAG, "restart after task removed failed", e);
        }
    }

    @Override
    public void onDestroy() {
        super.onDestroy();
        Log.d(TAG, "onDestroy");
        // 某些 ROM 会跳过 START_STICKY 的重启，这里主动补一刀。
        try {
            startService(new Intent(this, DaemonService.class));
        } catch (Throwable ignored) {
        }
    }

    /**
     * 安全地从任意进程拉起守护服务。
     *
     * <p>Android 12+ 禁止后台启动前台服务，若服务端进程是被后台的 ContentProvider
     * 访问拉起的，这里可能抛
     * {@code ForegroundServiceStartNotAllowedException}（{@link IllegalStateException}
     * 的子类）。此时不要放弃：等宿主回到前台（{@code doCreate()}）时会再次尝试。</p>
     */
    public static void start(Context context) {
        if (context == null) {
            return;
        }
        try {
            Intent intent = new Intent(context, DaemonService.class);
            if (BuildCompat.isOreo()) {
                context.startForegroundService(intent);
            } else {
                context.startService(intent);
            }
        } catch (Throwable e) {
            Log.w(TAG, "start daemon failed (will retry when foreground)", e);
        }
    }

    private void promoteToForeground() {
        Notification notification = buildNotification();
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                ServiceCompat.startForeground(this, NOTIFY_ID, notification,
                        ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            } else {
                startForeground(NOTIFY_ID, notification);
            }
        } catch (Throwable e) {
            // 通知不合法 / 权限缺失时不要让它把服务端进程带崩。
            Log.e(TAG, "startForeground failed", e);
        }
    }

    private Notification buildNotification() {
        NotificationCompat.Builder builder = new NotificationCompat.Builder(this, getChannelId())
                .setSmallIcon(resolveSmallIcon())
                .setContentTitle(getString(R.string.black_box_daemon_title))
                .setContentText(getString(R.string.black_box_daemon_text))
                .setCategory(NotificationCompat.CATEGORY_SERVICE)
                .setPriority(NotificationCompat.PRIORITY_MIN)
                .setVisibility(NotificationCompat.VISIBILITY_SECRET)
                .setOngoing(true)
                .setShowWhen(false)
                .setOnlyAlertOnce(true)
                .setSilent(true);

        PendingIntent contentIntent = buildContentIntent();
        if (contentIntent != null) {
            builder.setContentIntent(contentIntent);
        }
        return builder.build();
    }

    private PendingIntent buildContentIntent() {
        try {
            Intent launch = getPackageManager().getLaunchIntentForPackage(getPackageName());
            if (launch == null) {
                return null;
            }
            launch.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP);
            return PendingIntent.getActivity(this, 0, launch,
                    PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        } catch (Throwable ignored) {
            return null;
        }
    }

    /**
     * 通知栏小图标必须有效，否则系统会判定通知非法并拒绝前台服务。
     * 优先用 Bcore 自带的位图图标（避免 adaptive icon 被部分 ROM 判为非法），
     * 再退回宿主 app 图标 / 框架图标。
     */
    private int resolveSmallIcon() {
        try {
            return R.drawable.ic_launcher;
        } catch (Throwable ignored) {
        }
        try {
            int icon = getApplicationInfo().icon;
            if (icon != 0) {
                return icon;
            }
        } catch (Throwable ignored) {
        }
        return android.R.drawable.stat_notify_sync;
    }

    private String getChannelId() {
        return getPackageName() + CHANNEL_SUFFIX;
    }

    private void ensureNotificationChannel() {
        // 直接用 SDK_INT 判断（等价于 BuildCompat.isOreo()），后面的 getNotificationChannel
        // 也就不会再多判一次版本。
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
            return;
        }
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        if (nm == null) {
            return;
        }
        if (nm.getNotificationChannel(getChannelId()) != null) {
            return;
        }
        // IMPORTANCE_MIN：只在前台服务必需的“运行中”区域出现，不响铃、不弹窗。
        NotificationChannel channel = new NotificationChannel(getChannelId(),
                getString(R.string.black_box_daemon_channel), NotificationManager.IMPORTANCE_MIN);
        channel.setShowBadge(false);
        channel.setLockscreenVisibility(Notification.VISIBILITY_SECRET);
        nm.createNotificationChannel(channel);
    }

    public static class DaemonInnerService extends Service {
        @Override
        public void onCreate() {
            Log.i(TAG, "DaemonInnerService -> onCreate");
            super.onCreate();
        }

        @Override
        public int onStartCommand(Intent intent, int flags, int startId) {
            Log.i(TAG, "DaemonInnerService -> onStartCommand");
            // 注意：这里绝对不能 nm.cancel(DaemonService.NOTIFY_ID) 或 stopSelf()。
            // 旧实现取消守护进程的前台通知，导致 :black 进程被判定为 cached 并被冻结，
            // 于是 guest 的 bindService/resolveService 全部 DeadObjectException。
            // 保留一个额外的 started service 也能抬高进程优先级。
            return START_STICKY;
        }

        @Override
        public IBinder onBind(Intent intent) {
            return null;
        }

        @Override
        public void onDestroy() {
            Log.i(TAG, "DaemonInnerService -> onDestroy");
            super.onDestroy();
        }
    }
}
