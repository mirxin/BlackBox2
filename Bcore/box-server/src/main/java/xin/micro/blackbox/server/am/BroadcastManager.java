package xin.micro.blackbox.server.am;

import android.annotation.SuppressLint;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import xin.micro.blackbox.client.stub.StubBroadcastReceiver;
import xin.micro.blackbox.entity.am.PendingResultData;
import xin.micro.blackbox.entity.pm.BPackage;
import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.pm.PackageMonitor;
import xin.micro.blackbox.utils.Slog;

/**
 * Created by BlackBox on 2022/2/28.
 *
 * <p>每个虚拟包的静态广播接收器都会被注册到宿主进程，并在这里按包名登记，卸载/重装时成批反注册。
 * 本次整理：</p>
 * <ul>
 *     <li>单例字段补 {@code volatile}（原来的双检锁在 JMM 下不成立）并收紧到 private 构造器；</li>
 *     <li>注册广播的系统调用不再持 {@code receivers} 锁执行（锁内只做集合更新），
 *     避免 system_server 回调卡住所有包的注册；</li>
 *     <li>{@link #finishBroadcast(PendingResultData)} 补上从 {@code receiversData} 里移除条目
 *     —— 原来只 removeMessages，且取的是 map 里的旧对象，map 只增不减；</li>
 *     <li>SDK 33 的 {@code 2} 魔法数换成 {@link Context#RECEIVER_NOT_EXPORTED}。</li>
 * </ul>
 */
public class BroadcastManager implements PackageMonitor {
    public static final String TAG = "BroadcastManager";

    public static final int TIMEOUT = 9000;

    public static final int MSG_TIME_OUT = 1;
    public static final String ACTION_BOOT_COMPLETED = "android.intent.action.BOOT_COMPLETED";
    public static final String ACTION_CHECKIN_NOW = "com.google.android.gms.permission.CHECKIN_NOW";
    public static final String ACTION_CHECKIN_NOW_SERVER = "android.server.checkin.CHECKIN_NOW";
    public static final String ACTION_MODE_CHANGED = "android.location.MODE_CHANGED";
    public static final String ACTION_PROVIDERS_CHANGED = "android.location.PROVIDERS_CHANGED";
    public static final String ACTION_SIM_STATE_CHANGED = "android.intent.action.SIM_STATE_CHANGED";
    private static final Set<String> SYSTEM_ACTIONS = new HashSet<>();
    private static volatile BroadcastManager broadcastManager;

    static {
        SYSTEM_ACTIONS.add("android.accounts.LOGIN_ACCOUNTS_CHANGED");
        SYSTEM_ACTIONS.add(ACTION_BOOT_COMPLETED);
        SYSTEM_ACTIONS.add(ACTION_CHECKIN_NOW);
        SYSTEM_ACTIONS.add(ACTION_CHECKIN_NOW_SERVER);
        SYSTEM_ACTIONS.add(ACTION_MODE_CHANGED);
        SYSTEM_ACTIONS.add(ACTION_PROVIDERS_CHANGED);
        SYSTEM_ACTIONS.add(ACTION_SIM_STATE_CHANGED);
    }

    private final BActivityManagerService ams;
    private final BPackageManagerService pms;
    /**
     * 包名 → 已注册到宿主的接收器。所有读写都要持有它自身的锁。
     */
    private final Map<String, List<BroadcastReceiver>> receivers = new HashMap<>();
    private final Map<String, PendingResultData> receiversData = new HashMap<>();
    private final Handler handler =
            new Handler(Looper.getMainLooper()) {
                @Override
                public void handleMessage(Message msg) {
                    super.handleMessage(msg);
                    if (msg.what == MSG_TIME_OUT) {
                        try {
                            PendingResultData data = (PendingResultData) msg.obj;
                            data.build().finish();
                            Slog.d(TAG, "Timeout Receiver: " + data);
                        } catch (Throwable ignore) {
                        }
                    }
                }
            };

    private BroadcastManager(BActivityManagerService ams, BPackageManagerService pms) {
        this.ams = ams;
        this.pms = pms;
    }

    public static BroadcastManager startSystem(
            BActivityManagerService ams, BPackageManagerService pms) {
        BroadcastManager manager = broadcastManager;
        if (manager == null) {
            synchronized (BroadcastManager.class) {
                manager = broadcastManager;
                if (manager == null) {
                    manager = new BroadcastManager(ams, pms);
                    broadcastManager = manager;
                }
            }
        }
        return manager;
    }

    public static boolean isBlackAction(String str) {
        return SYSTEM_ACTIONS.contains(str);
    }

    public static String proxySystemAction(String str) {
        return "fake.black." + str;
    }

    @SuppressLint("UnspecifiedRegisterReceiverFlag")
    private static void registerReceiver(BroadcastReceiver receiver, IntentFilter filter) {
        Context context = ServiceCore.getInstance().getContext();
        if (Build.VERSION.SDK_INT >= 33) {
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        } else {
            context.registerReceiver(receiver, filter);
        }
    }

    public void startup() {
        pms.addPackageMonitor(this);
        for (BPackageSettings bPackageSetting : pms.getBPackageSettings()) {
            registerPackage(bPackageSetting.pkg);
        }
    }

    /**
     * 注册一个虚拟包声明的全部静态接收器。{@code Context.registerReceiver} 是跨进程调用，
     * 一律放在 {@code receivers} 锁外，避免 system_server 回调时把注册流程整体卡住。
     */
    private void registerPackage(BPackage bPackage) {
        for (BPackage.Activity receiver : bPackage.receivers) {
            for (BPackage.ActivityIntentInfo intent : receiver.intents) {
                // 新增功能1：类型转换获取IntentFilter
                BPackage.IntentInfo intentInfo = (BPackage.IntentInfo) intent;
                IntentFilter intentFilter = intentInfo.intentFilter;
                // 新增功能2：黑名单Action处理
                if (intentFilter != null) {
                    int countActions = intentFilter.countActions();
                    for (int i = 0; i < countActions; i++) {
                        String action = intentFilter.getAction(i);
                        if (isBlackAction(action)) {
                            intentFilter.addAction(proxySystemAction(action));
                        }
                    }
                }
                StubBroadcastReceiver stubBroadcastReceiver = new StubBroadcastReceiver();
                registerReceiver(stubBroadcastReceiver, intentFilter);
                addReceiver(bPackage.packageName, stubBroadcastReceiver);
            }
        }
    }

    private void addReceiver(String packageName, BroadcastReceiver receiver) {
        synchronized (receivers) {
            List<BroadcastReceiver> broadcastReceivers = receivers.get(packageName);
            if (broadcastReceivers == null) {
                broadcastReceivers = new ArrayList<>();
                receivers.put(packageName, broadcastReceivers);
            }
            broadcastReceivers.add(receiver);
        }
    }

    public void sendBroadcast(PendingResultData pendingResultData) {
        synchronized (receiversData) {
            // Slog.d(TAG, "sendBroadcast: " + pendingResultData);
            receiversData.put(pendingResultData.bToken, pendingResultData);
            Message obtain = Message.obtain(handler, MSG_TIME_OUT, pendingResultData);
            handler.sendMessageDelayed(obtain, TIMEOUT);
        }
    }

    public void finishBroadcast(PendingResultData data) {
        PendingResultData pending;
        synchronized (receiversData) {
            // Slog.d(TAG, "finishBroadcast: " + data);
            pending = receiversData.remove(data.bToken);
        }
        if (pending != null) {
            // 漏掉 removeMessages 这条路径时，超时消息会真的触发，把已经 finish 的 receiver 再 finish 一次。
            handler.removeMessages(MSG_TIME_OUT, pending);
        }
    }

    @Override
    public void onPackageUninstalled(String packageName, boolean removeApp, int userId) {
        if (!removeApp) {
            return;
        }
        List<BroadcastReceiver> broadcastReceivers;
        synchronized (receivers) {
            broadcastReceivers = receivers.remove(packageName);
        }
        if (broadcastReceivers == null) {
            return;
        }
        Slog.d(TAG, "unregisterReceiver Package: " + packageName + ", size: " + broadcastReceivers.size());
        Context context = ServiceCore.getInstance().getContext();
        for (BroadcastReceiver broadcastReceiver : broadcastReceivers) {
            try {
                context.unregisterReceiver(broadcastReceiver);
            } catch (Throwable ignored) {
            }
        }
    }

    @Override
    public void onPackageInstalled(String packageName, int userId) {
        synchronized (receivers) {
            receivers.remove(packageName);
        }
        BPackageSettings bPackageSetting = pms.getBPackageSetting(packageName);
        if (bPackageSetting != null) {
            registerPackage(bPackageSetting.pkg);
        }
    }
}
