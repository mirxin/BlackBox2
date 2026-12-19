package xin.micro.blackboxa;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.app.KeyguardManager;
import android.content.pm.PackageInfo;
import android.os.PowerManager;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import xin.micro.blackbox.share.plugins.PluginDescriptor;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.IronCore;
import xin.micro.blackbox.entity.pm.InstalledPackage;
import xin.micro.blackboxa.data.LinkProcess;
import xin.micro.blackboxa.data.LinkRepository;

/**
 * 命令行控制入口：把插件管理能力（安装 / 卸载 / 启用 / 停用 / 列举）暴露成一条广播，
 * 方便在没有界面、没有 adb root 的情况下用 shell 驱动。
 *
 * <pre>
 * adb shell am broadcast \
 *   -n xin.micro.blackboxa64/xin.micro.blackboxa.ControlApiReceiver \
 *   -a xin.micro.blackboxa64.API_CALL \
 *   --es cmd "install_plugin" \
 *   --es path "/sdcard/Download/kirito.zip"
 * </pre>
 *
 * <p><b>{@code -n} 里的类名必须写全限定名，不能用 {@code .ControlApiReceiver} 简写。</b>
 * {@code ComponentName.unflattenFromString} 把 {@code pkg/.Cls} 展开成
 * {@code pkg + ".Cls"}，而本工程的 {@code applicationId}（{@code xin.micro.blackboxa64}）
 * 与 {@code namespace}（{@code xin.micro.blackboxa}）不同，简写会展开成
 * {@code xin.micro.blackboxa64.ControlApiReceiver} —— 这个类不存在。此时 AMS 不会报错，
 * 只会安静地产生一条 {@code terminalCount=0} 的广播记录，命令行照常打印
 * {@code Broadcast completed: result=0}（无 data），表现得和「接收者没匹配上」完全一样。
 * 用 {@code cmd=help} 可以随时取到正确的组件名。</p>
 *
 * <h3>为什么是广播</h3>
 * <p>宿主自己的 UI 已经在 {@code PluginManagerActivity} 里调用了
 * {@link PluginManager}，但自动化场景（CI、脚本批量装机、远程调试）拿不到界面。
 * 广播是唯一不需要打开 Activity、也不需要额外进程/服务的入口。</p>
 *
 * <h3>安全</h3>
 * <p>接收器在清单里声明了 {@code android:permission="android.permission.DUMP"}。
 * 该属性是 AMS 对<b>发送方</b>做的校验（见 {@code BroadcastQueue} 的
 * {@code checkComponentPermission}），而 DUMP 是 {@code signature|privileged|development}，
 * shell 持有，普通第三方应用发不进来。所以这里不再自行判定 uid —— 注意
 * {@code onReceive} 里 {@code Binder.getCallingUid()} 拿到的是宿主自己的 uid，
 * 不是发送方的，用来自判权毫无意义。</p>
 *
 * <h3>结果回显（两条通道）</h3>
 * <p><b>1. 广播结果。</b>{@code am broadcast} 发出的一定是<b>有序广播</b>
 * （{@code ActivityManagerShellCommand.runSendBroadcast} 写死 {@code ordered = true}
 * 并 {@code waitForFinish()}），所以可以把结果写进 resultCode / resultData，
 * 命令行会直接打印出来：</p>
 * <pre>
 * Broadcast completed: result=0, data="{\"ok\":true,...}"
 * </pre>
 * <p>result=0 表示成功，1 表示失败；data 始终是一段 JSON。</p>
 *
 * <p><b>2. 落盘（不依赖 logcat 与广播回显）。</b>每次执行的结果都会写到</p>
 * <pre>
 * /sdcard/Android/data/xin.micro.blackboxa64/files/control-api/last.json   最近一次（含 result / time）
 * /sdcard/Android/data/xin.micro.blackboxa64/files/control-api/history.log  追加流水
 * </pre>
 * <p>以及应用私有目录 {@code files/control-api/} 下的同名副本。外部目录那一份
 * 用 {@code adb pull} 直接就能取，不需要 root。之所以要两条通道：命令行只打印
 * {@code result=N} 而<b>不带 data</b> 时，无法区分「接收者没匹配上」、
 * 「进程冷启动就崩了」、「接收者跑了但没写结果」——落盘能直接区分。</p>
 *
 * <h3>自检：cmd=ping</h3>
 * <p>用 {@code --es cmd "ping"} 发一条。它<b>不碰</b> {@link PluginManager}，
 * 只回进程名 / pid / 是否有序广播 / 是否成功落盘。先 ping 通了再试真命令，
 * 能把「广播没送到」和「插件管理炸了」分开。</p>
 *
 * <h3>生效时机</h3>
 * <p>插件加载点唯一在 {@code ProcessCore.init(Context)}，且<b>没有卸载/热重载</b>：
 * 新装的插件要等虚拟应用进程下次启动才会被加载，主进程侧的插件则要重启宿主。
 * 安装成功后返回的 JSON 里带有 {@code "note"} 说明这一点。</p>
 *
 * <h3>超时</h3>
 * <p>用 {@link #goAsync()} 把 IO 挪出主线程。有序广播的收尾预算是 10 秒（前台），
 * 装一个几十 MB 的插件理论上可能超时：超时后 AMS 会打一条
 * {@code Broadcast of Intent ...} 的 ANR 日志，命令本身仍会执行完，只是结果回显丢掉。
 * 小插件（本工程的插件都只有 classes.dex）远在这个预算内。</p>
 */
public class ControlApiReceiver extends BroadcastReceiver {

    private static final String TAG = "ControlApi";

    /** 与清单里 intent-filter 的 action 保持一致（前缀由 ${applicationId} 占位符展开）。 */
    private static final String ACTION_SUFFIX = ".API_CALL";

    private static final String EXTRA_CMD = "cmd";
    private static final String EXTRA_PATH = "path";
    private static final String EXTRA_ID = "id";
    private static final String EXTRA_ENABLED = "enabled";
    private static final String EXTRA_PACKAGE = "package";
    private static final String EXTRA_USER = "user";
    private static final String EXTRA_X = "x";
    private static final String EXTRA_Y = "y";
    private static final String EXTRA_KEY = "key";
    private static final String DEBUG_INPUT_ACTION = "xin.micro.blackboxa64.DEBUG_INPUT";

    /** 成功。 */
    private static final int RESULT_OK_CODE = 0;
    /** 失败（参数缺失、IO 异常、插件不存在……）。 */
    private static final int RESULT_ERROR_CODE = 1;

    /**
     * 所有命令串行执行：{@link PluginManager} 的写操作本身是 {@code synchronized}，
     * 但串行化还能保证「先装再列」这种脚本里两条广播的先后顺序与发出顺序一致。
     */
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor(runnable -> {
        Thread thread = new Thread(runnable, "control-api");
        thread.setDaemon(true);
        return thread;
    });

    @Override
    public void onReceive(Context context, Intent intent) {
        if (intent == null) {
            Log.w(TAG, "onReceive with null intent");
            return;
        }
        String action = intent.getAction();
        // 清单里写死了 ${applicationId}.API_CALL，但 applicationId 变了/被改包名后
        // 仍希望命令可用，所以这里按后缀匹配，不比对完整字符串。
        // action 为 null 也放行：用 -n 指定组件时 action 可以省略，而能走到这里的
        // 发送方已经通过了清单里的 DUMP 权限校验。
        if (action != null && !action.endsWith(ACTION_SUFFIX)) {
            Log.w(TAG, "Ignore broadcast with unexpected action: " + action);
            return;
        }

        // 有序性只能在 onReceive 里从 receiver 自身取：PendingResult 没有这个查询方法，
        // 而非有序广播上调用 setResult* 会抛 RuntimeException（checkSynchronousHint）。
        boolean ordered = isOrderedBroadcast();
        final String cmd = trim(intent.getStringExtra(EXTRA_CMD));
        final String path = trim(intent.getStringExtra(EXTRA_PATH));
        final String id = trim(intent.getStringExtra(EXTRA_ID));
        final boolean enabled = intent.getBooleanExtra(EXTRA_ENABLED, true);
        final String packageName = trim(intent.getStringExtra(EXTRA_PACKAGE));
        final int userId = intent.getIntExtra(EXTRA_USER, 0);
        final int x = intent.getIntExtra(EXTRA_X, -1);
        final int y = intent.getIntExtra(EXTRA_Y, -1);
        final int key = intent.getIntExtra(EXTRA_KEY, -1);
        final Context appContext = context.getApplicationContext() != null
                ? context.getApplicationContext() : context;
        final PendingResult pendingResult = goAsync();

        Log.i(TAG, "onReceive cmd=" + cmd + " ordered=" + ordered
                + " goAsync=" + (pendingResult != null));
        // 这一行落盘就证明：清单匹配、DUMP 权限校验、进程冷启动全都过了。
        // 若命令行仍只有 result=0 而无 data，问题就缩小到工作线程/超时，
        // 不再是「广播没送到」。
        ControlApiStore.recordDelivery(appContext, "onReceive cmd=" + cmd
                + " ordered=" + ordered + " goAsync=" + (pendingResult != null)
                + " process=" + ControlApiStore.processName()
                + " pid=" + android.os.Process.myPid());

        WORKER.execute(() -> {
            JSONObject response;
            int code;
            try {
                response = execute(appContext, cmd, path, id, enabled, packageName, userId,
                        x, y, key, ordered);
                code = RESULT_OK_CODE;
            } catch (Throwable error) {
                response = errorResponse(cmd, error);
                code = RESULT_ERROR_CODE;
            }
            publish(appContext, pendingResult, ordered, code, response.toString());
        });
    }

    // ------------------------------------------------------------------
    // 命令分发
    // ------------------------------------------------------------------

    private static JSONObject execute(Context context, String cmd, String path, String id,
            boolean enabled, String packageName, int userId, int x, int y, int key,
            boolean ordered) throws Exception {
        if (cmd == null || cmd.isEmpty() || "help".equalsIgnoreCase(cmd)) {
            return help(context, ordered);
        }
        switch (cmd.toLowerCase(Locale.ROOT)) {
            case "ping":
                return ping(context, ordered);
            case "install_plugin":
            case "install":
                return installPlugin(context, path, id);
            case "remove_plugin":
            case "uninstall_plugin":
            case "uninstall":
                return removePlugin(context, id);
            case "set_plugin_enabled":
                return setPluginEnabled(context, id, enabled);
            case "enable_plugin":
            case "enable":
                return setPluginEnabled(context, id, true);
            case "disable_plugin":
            case "disable":
                return setPluginEnabled(context, id, false);
            case "list_plugins":
            case "list":
                return listPlugins(context);
            case "launch_app":
            case "launch":
                return launchApp(packageName, userId);
            case "exit_app":
            case "kill_app":
            case "close_app":
            case "exit":
                return exitApp(packageName, userId);
            case "exit_all":
            case "kill_all":
                return exitAll();
            case "list_apps":
            case "apps":
                return listApps(userId);
            case "tap":
                return sendDebugInput(context, x, y, -1);
            case "key":
                return sendDebugInput(context, x, y, key);
            case "screenshot":
                return sendDebugExtra(context, "shot");
            case "dump_ui":
                return sendDebugExtra(context, "dump");
            case "state":
                return state(context);
            case "wake":
                return wake(context);
            case "keep_awake":
                return keepAwake(context);
            case "launch_real":
                return launchReal(context, packageName);
            case "lock_overlay":
                return lockOverlay(context, enabled);
            default:
                throw new IllegalArgumentException("未知命令：" + cmd + "（可用命令见 cmd=help）");
        }
    }

    /**
     * 自检命令：只回进程/广播通道的事实，<b>不碰</b> {@link PluginManager}。
     *
     * <p>用途是把故障面切开：ping 有回显 ⇒ 广播确实送到、进程起来了、结果通道通；
     * ping 没回显 ⇒ 问题在清单匹配、进程冷启动或权限校验，与插件管理无关。</p>
     */
    private static JSONObject ping(Context context, boolean ordered) throws Exception {
        JSONObject data = new JSONObject();
        data.put("process", ControlApiStore.processName());
        data.put("pid", android.os.Process.myPid());
        data.put("package", context.getPackageName());
        data.put("ordered", ordered);
        data.put("sdk", Build.VERSION.SDK_INT);
        data.put("time", System.currentTimeMillis());
        data.put("stateDir", stateDirPath(context));
        return ok("ping", data);
    }

    private static JSONObject installPlugin(Context context, String path, String id)
            throws Exception {
        Uri uri = resolveUri(path);
        File staged = null;
        if (id != null) {
            // 插件 ID 由文件名决定（见 PluginManager.importPlugin），脚本手里的文件名
            // 往往不是合法 ID（download.zip、kirito-1.2.3.zip…）。指定 id 时在应用
            // 缓存目录里落一份 <id>.zip 的副本，交给 PluginManager 走正常流程。
            if (!id.matches("[A-Za-z][A-Za-z0-9_.-]*")) {
                throw new IllegalArgumentException("id 必须以字母开头，只含字母/数字/_ . -：" + id);
            }
            staged = stageArchive(context, uri, id);
            uri = Uri.fromFile(staged);
        }
        try {
            PluginDescriptor descriptor = PluginManager.importPlugin(context, uri);
            JSONObject data = describe(descriptor);
            data.put("note", "插件已写入宿主私有目录；虚拟应用进程下次启动时加载，主进程插件需重启宿主");
            return ok("install_plugin", data);
        } finally {
            if (staged != null) {
                // 只是中转副本，PluginManager 已经把内容拷进 files/plugins 了
                staged.delete();
            }
        }
    }

    /** 把 {@code source} 拷成 {@code <cacheDir>/<id>.zip}，供 PluginManager 按 ID 安装。 */
    private static File stageArchive(Context context, Uri source, String id) throws IOException {
        File dir = new File(context.getCacheDir(), ControlApiStore.DIR_NAME);
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("无法创建临时目录：" + dir);
        }
        File target = new File(dir, id + ".zip");
        try (InputStream input = context.getContentResolver().openInputStream(source)) {
            if (input == null) {
                throw new IOException("无法读取插件文件：" + source);
            }
            try (OutputStream output = new FileOutputStream(target)) {
                byte[] buffer = new byte[8192];
                int count;
                while ((count = input.read(buffer)) != -1) {
                    output.write(buffer, 0, count);
                }
            }
        }
        return target;
    }

    private static JSONObject removePlugin(Context context, String id) throws Exception {
        if (id == null || id.isEmpty()) {
            throw new IllegalArgumentException("缺少 id 参数");
        }
        PluginManager.removePlugin(context, id);
        JSONObject data = new JSONObject();
        data.put("id", id);
        data.put("note", "插件文件与私有数据已删除；正在运行的虚拟应用不受影响");
        return ok("remove_plugin", data);
    }

    private static JSONObject setPluginEnabled(Context context, String id, boolean enabled)
            throws Exception {
        if (id == null || id.isEmpty()) {
            throw new IllegalArgumentException("缺少 id 参数");
        }
        boolean current = PluginManager.setPluginEnabled(context, id, enabled);
        JSONObject data = new JSONObject();
        data.put("id", id);
        data.put("enabled", current);
        return ok(enabled ? "enable_plugin" : "disable_plugin", data);
    }

    private static JSONObject listPlugins(Context context) throws Exception {
        List<PluginDescriptor> plugins = PluginManager.getInstalledPlugins(context);
        JSONArray array = new JSONArray();
        for (PluginDescriptor plugin : plugins) {
            array.put(describe(plugin));
        }
        JSONObject data = new JSONObject();
        data.put("count", array.length());
        data.put("plugins", array);
        return ok("list_plugins", data);
    }

    /** 启动一个已安装到虚拟空间的访客应用。 */
    private static JSONObject launchApp(String packageName, int userId) throws Exception {
        if (packageName == null || packageName.isEmpty()) {
            throw new IllegalArgumentException("缺少 package 参数");
        }
        boolean launched;
        try {
            launched = IronCore.getInstance().launchApk(packageName, userId);
        } catch (Throwable error) {
            throw new IllegalStateException("启动失败：" + packageName + " (user=" + userId + ")："
                    + error, error);
        }
        if (!launched) {
            throw new IllegalStateException("无法解析启动 Intent：" + packageName
                    + "（确认应用已安装到用户 " + userId + " 且存在 LAUNCHER/INFO Activity）");
        }
        JSONObject data = new JSONObject();
        data.put("package", packageName);
        data.put("userId", userId);
        data.put("launched", true);
        return ok("launch_app", data);
    }

    /** 结束一个虚拟应用在该用户下的全部进程（主进程与子孙进程）。 */
    private static JSONObject exitApp(String packageName, int userId) throws Exception {
        if (packageName == null || packageName.isEmpty()) {
            throw new IllegalArgumentException("缺少 package 参数");
        }
        List<LinkProcess> processes = LinkRepository.getProcesses();
        // 先找包名精确匹配的进程，再沿 parentVpid 把 exec 出来的 native 子进程也收进来
        // （它们的 packageName 可能是空的，只能靠祖先链归属）。
        java.util.Set<Integer> vpids = new java.util.HashSet<>();
        for (LinkProcess process : processes) {
            if (packageName.equals(process.packageName) && process.userId == userId) {
                vpids.add(process.vpid);
            }
        }
        boolean changed = true;
        while (changed) {
            changed = false;
            for (LinkProcess process : processes) {
                if (vpids.contains(process.parentVpid) && vpids.add(process.vpid)) {
                    changed = true;
                }
            }
        }
        JSONArray killed = new JSONArray();
        int delivered = 0;
        for (LinkProcess process : processes) {
            if (!vpids.contains(process.vpid)) {
                continue;
            }
            int count = LinkRepository.quit(process.pid);
            delivered += count;
            killed.put(process.pid);
        }
        JSONObject data = new JSONObject();
        data.put("package", packageName);
        data.put("userId", userId);
        data.put("matched", vpids.size());
        data.put("pids", killed);
        data.put("delivered", delivered);
        data.put("note", "已请求结束该虚拟应用在用户下的全部进程");
        return ok("exit_app", data);
    }

    /** 结束全部虚拟应用进程（不杀宿主自身进程）。 */
    private static JSONObject exitAll() throws Exception {
        int delivered = LinkRepository.quitAll();
        JSONObject data = new JSONObject();
        data.put("delivered", delivered);
        data.put("note", "已请求结束全部虚拟应用进程");
        return ok("exit_all", data);
    }

    /** 列出某用户下已安装到虚拟空间的包名，便于脚本发现 package 参数。 */
    private static JSONObject listApps(int userId) throws Exception {
        List<InstalledPackage> packages =
                IronCore.getInstance().getBPackageManager().getInstalledPackagesAsUser(userId);
        JSONArray names = new JSONArray();
        if (packages != null) {
            for (InstalledPackage installed : packages) {
                if (installed != null && installed.packageName != null) {
                    names.put(installed.packageName);
                }
            }
        }
        JSONObject data = new JSONObject();
        data.put("userId", userId);
        data.put("count", names.length());
        data.put("packages", names);
        return ok("list_apps", data);
    }

    /** 把 tap / key 通过应用内广播交给访客进程的 DebugInputBridge。 */
    private static JSONObject sendDebugInput(Context context, int x, int y, int key)
            throws Exception {
        Intent input = new Intent(DEBUG_INPUT_ACTION);
        input.putExtra(EXTRA_X, (float) x);
        input.putExtra(EXTRA_Y, (float) y);
        input.putExtra(EXTRA_KEY, key);
        context.sendBroadcast(input);
        JSONObject data = new JSONObject();
        data.put("x", x);
        data.put("y", y);
        data.put("key", key);
        data.put("note", "已转发到访客进程（DebugInputBridge）");
        return ok(key >= 0 ? "key" : "tap", data);
    }

    private static JSONObject sendDebugExtra(Context context, String extra) throws Exception {
        Intent input = new Intent(DEBUG_INPUT_ACTION);
        input.putExtra(extra, true);
        context.sendBroadcast(input);
        JSONObject data = new JSONObject();
        data.put("extra", extra);
        data.put("note", "已转发到访客进程（DebugInputBridge），结果见 logcat 的 DebugInput 标签");
        return ok(extra, data);
    }

    private static JSONObject lockOverlay(Context context, boolean enabled) throws Exception {
        File flag = new File(context.getFilesDir(), "force_show_when_locked");
        if (enabled) {
            FileOutputStream out = new FileOutputStream(flag);
            out.write(1);
            out.close();
        } else {
            if (flag.exists() && !flag.delete()) {
                throw new IOException("删除标记文件失败：" + flag);
            }
        }
        JSONObject data = new JSONObject();
        data.put("enabled", enabled);
        data.put("path", flag.getAbsolutePath());
        data.put("note", "仅调试：访客 Activity resume 时检查此文件，存在则 setShowWhenLocked/turnScreenOn");
        return ok("lock_overlay", data);
    }

    private static JSONObject state(Context context) throws Exception {
        JSONObject data = new JSONObject();
        PowerManager power = (PowerManager) context.getSystemService(Context.POWER_SERVICE);
        KeyguardManager keyguard =
                (KeyguardManager) context.getSystemService(Context.KEYGUARD_SERVICE);
        data.put("interactive", power != null && power.isInteractive());
        data.put("keyguardLocked", keyguard != null && keyguard.isKeyguardLocked());
        data.put("deviceSecure", keyguard != null && keyguard.isDeviceSecure());
        android.util.DisplayMetrics metrics = context.getResources().getDisplayMetrics();
        data.put("display", metrics.widthPixels + "x" + metrics.heightPixels);
        PackageInfo info = context.getPackageManager().getPackageInfo(
                context.getPackageName(), 0);
        data.put("lastUpdateTime", info.lastUpdateTime);
        data.put("sourceDir", info.applicationInfo.sourceDir);
        data.put("nativeLibraryDir", info.applicationInfo.nativeLibraryDir);
        JSONArray processes = new JSONArray();
        for (LinkProcess process : LinkRepository.getProcesses()) {
            JSONObject item = new JSONObject();
            item.put("pid", process.pid);
            item.put("vpid", process.vpid);
            item.put("package", process.packageName);
            item.put("process", process.processName);
            item.put("userId", process.userId);
            processes.put(item);
        }
        data.put("processes", processes);
        return ok("state", data);
    }

    private static JSONObject wake(Context context) throws Exception {
        Intent wake = new Intent(context, DebugWakeActivity.class);
        wake.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        context.startActivity(wake);
        JSONObject data = new JSONObject();
        data.put("note", "已拉起 DebugWakeActivity：点亮屏幕并尝试解除无密码锁屏，800ms 后结束");
        return ok("wake", data);
    }

    private static JSONObject keepAwake(Context context) throws Exception {
        Intent wake = new Intent(context, DebugWakeActivity.class);
        wake.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        wake.putExtra("keep", true);
        context.startActivity(wake);
        JSONObject data = new JSONObject();
        data.put("note", "DebugWakeActivity 保持前台并 FLAG_KEEP_SCREEN_ON；解锁后屏幕不会自动熄灭");
        return ok("keep_awake", data);
    }

    private static JSONObject launchReal(Context context, String packageName) throws Exception {
        if (packageName == null || packageName.isEmpty()) {
            throw new IllegalArgumentException("缺少 package 参数");
        }
        Intent launch = context.getPackageManager().getLaunchIntentForPackage(packageName);
        if (launch == null) {
            throw new IllegalStateException("找不到真实安装包的启动 Intent：" + packageName);
        }
        // 广播接收器是后台上下文，Android 12 会拦截后台 startActivity；借一个前台 Activity
        // 中转，确保真实包的 Activity 真正能拉起。
        Intent relay = new Intent(context, DebugWakeActivity.class);
        relay.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP
                | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        relay.putExtra("launch_package", packageName);
        context.startActivity(relay);
        JSONObject data = new JSONObject();
        data.put("package", packageName);
        data.put("component", launch.getComponent() != null
                ? launch.getComponent().flattenToShortString() : null);
        data.put("note", "按真实安装包直接启动（绕过 BlackBox 虚拟空间），用于对比宿主环境崩溃");
        return ok("launch_real", data);
    }

    private static JSONObject help(Context context, boolean ordered) throws Exception {
        JSONArray commands = new JSONArray();
        commands.put("ping             自检：只回进程与广播通道信息，不碰 PluginManager");
        commands.put("install_plugin   --es path <zip 绝对路径或 content:// URI> [--es id <插件 ID>]");
        commands.put("remove_plugin    --es id <插件 ID>");
        commands.put("enable_plugin    --es id <插件 ID>");
        commands.put("disable_plugin   --es id <插件 ID>");
        commands.put("set_plugin_enabled --es id <插件 ID> --ez enabled true|false");
        commands.put("list_plugins");
        commands.put("launch_app       --es package <包名> [--ei user 0]   启动虚拟应用");
        commands.put("exit_app         --es package <包名> [--ei user 0]   结束该虚拟应用的全部进程");
        commands.put("exit_all                                            结束全部虚拟应用进程");
        commands.put("list_apps        [--ei user 0]                      列出用户下已安装到虚拟空间的包名");
        commands.put("tap              [--ei x 540 --ei y 1200]           向当前访客 Activity 注入一次触摸（缺省点屏幕中间）");
        commands.put("key              --ei key 4                         向当前访客 Activity 注入一次按键（4=BACK）");
        commands.put("screenshot       截图并缩放为 360 宽 JPEG，base64 分块写 logcat 的 DebugInput 标签");
        commands.put("dump_ui          把当前 Activity 的 View 树与坐标写 logcat 的 DebugInput 标签");
        commands.put("state           报屏幕/锁屏/安装包版本与当前 link 进程");
        commands.put("wake            点亮屏幕并尝试解除无密码锁屏（DebugWakeActivity，800ms 后自动结束）");
        commands.put("keep_awake      点亮屏幕并保持 FLAG_KEEP_SCREEN_ON（需人工解锁一次，方便无锁屏对比测试）");
        commands.put("launch_real     --es package <包名>                 按真实系统安装包直接启动（绕过虚拟空间）");
        commands.put("lock_overlay    --ez enabled true|false     调试：允许访客 Activity 显示在锁屏之上");
        JSONObject data = new JSONObject();
        data.put("commands", commands);
        // 运行时取真实值：applicationId 与 namespace 不同，手写 `<applicationId>/.Cls`
        // 这种占位符正是最容易踩坑的地方（见类注释），所以这里直接回可复制的完整组件名。
        String pkg = context.getPackageName();
        data.put("action", pkg + ACTION_SUFFIX);
        data.put("component", pkg + "/" + ControlApiReceiver.class.getName());
        data.put("usage", "adb shell am broadcast -n " + pkg + "/"
                + ControlApiReceiver.class.getName() + " -a " + pkg + ACTION_SUFFIX
                + " --es cmd <command>");
        data.put("ordered", ordered);
        data.put("stateDir", stateDirPath(context));
        return ok("help", data);
    }

    // ------------------------------------------------------------------
    // 参数处理
    // ------------------------------------------------------------------

    /**
     * 把 {@code path} 参数转成 {@link PluginManager#importPlugin} 能吃的 Uri。
     *
     * <p>{@code PluginManager} 用 {@code ContentResolver.openInputStream} 读取，它原生支持
     * {@code content://} 与 {@code file://}（file 走 {@code FileInputStream}），所以普通
     * 绝对路径用 {@link Uri#fromFile} 包一层即可；这里不会把 Uri 交给别的进程，
     * 不存在 {@code FileUriExposedException} 的问题。</p>
     *
     * <p>插件 ID 由文件名推导（{@code kirito.zip} → {@code kirito}），因此
     * {@link Uri#fromFile} 的 lastPathSegment 恰好就是需要的文件名。</p>
     */
    private static Uri resolveUri(String path) throws IOException {
        if (path == null || path.isEmpty()) {
            throw new IllegalArgumentException("缺少 path 参数");
        }
        String lower = path.toLowerCase(Locale.ROOT);
        if (lower.startsWith("content://") || lower.startsWith("file://")
                || lower.startsWith("android.resource://")) {
            return Uri.parse(path);
        }
        File file = new File(path);
        if (!file.isAbsolute()) {
            throw new IllegalArgumentException("path 必须是绝对路径：" + path);
        }
        if (!file.isFile()) {
            throw new IOException("文件不存在：" + path);
        }
        // /sdcard 上的文件在 targetSdk>=30 时需要「所有文件访问权限」，
        // 没有授权时 canRead() 为 false —— 直接给出可操作的提示，而不是抛 EACCES。
        if (!file.canRead()) {
            throw new IOException("没有读取权限：" + path
                    + "（请授予 MANAGE_EXTERNAL_STORAGE，或把插件放到应用可读目录并改用 content:// URI）");
        }
        return Uri.fromFile(file);
    }

    private static String trim(String value) {
        if (value == null) {
            return null;
        }
        String trimmed = value.trim();
        return trimmed.isEmpty() ? null : trimmed;
    }

    private static JSONObject describe(PluginDescriptor descriptor) throws Exception {
        JSONObject json = new JSONObject();
        json.put("id", descriptor.id);
        json.put("name", descriptor.name);
        json.put("description", descriptor.description);
        json.put("versionCode", descriptor.versionCode);
        json.put("apiVersion", descriptor.apiVersion);
        json.put("dex", descriptor.dex);
        json.put("entries", descriptor.describeEntries());
        json.put("enabled", descriptor.enabled);
        return json;
    }

    private static JSONObject ok(String cmd, JSONObject data) throws Exception {
        JSONObject response = new JSONObject();
        response.put("ok", true);
        response.put("cmd", cmd);
        response.put("data", data);
        return response;
    }

    private static JSONObject errorResponse(String cmd, Throwable error) {
        JSONObject response = new JSONObject();
        try {
            response.put("ok", false);
            response.put("cmd", cmd == null ? "" : cmd);
            response.put("error", error.getClass().getSimpleName());
            String message = error.getMessage();
            response.put("message", message == null || message.isEmpty()
                    ? error.toString() : message);
        } catch (Exception ignored) {
            // JSONObject 的 put 在极端情况下才会失败，这里兜底返回一个最小对象
        }
        Log.w(TAG, "Command failed: " + cmd, error);
        return response;
    }

    // ------------------------------------------------------------------
    // 结果回显
    // ------------------------------------------------------------------

    /**
     * 回显结果：<b>先落盘，再写广播结果</b>。
     *
     * <p>顺序是刻意的 —— 广播结果只对「发送方还在等」的这一条命令有效，而且命令行在
     * 超时/崩溃时会丢掉 data；落盘则是事后唯一能查的证据。所以哪怕
     * {@code setResultData} 抛异常，磁盘上也已经有记录了。</p>
     *
     * <p>非有序广播上调用 {@code setResult*} 会抛 {@link RuntimeException}
     * （{@code BroadcastReceiver#checkSynchronousHint}），所以必须先看 {@code ordered}。</p>
     */
    private static void publish(Context context, PendingResult pendingResult, boolean ordered,
            int code, String json) {
        record(context, code, json);
        if (pendingResult == null) {
            // 非有序广播（goAsync 返回 null）时没有结果通道，落盘就是唯一出口
            Log.w(TAG, "No pending result (unordered broadcast), result persisted only");
            return;
        }
        try {
            if (ordered) {
                pendingResult.setResultCode(code);
                pendingResult.setResultData(json);
                Bundle extras = new Bundle();
                extras.putString("json", json);
                pendingResult.setResultExtras(extras);
            }
        } catch (Throwable error) {
            Log.w(TAG, "Unable to publish result", error);
        } finally {
            try {
                pendingResult.finish();
            } catch (Throwable ignored) {
                // finish 失败只意味着 AMS 侧已经超时收尾，无需处理
            }
        }
    }

    // ------------------------------------------------------------------
    // 结果落盘
    // ------------------------------------------------------------------

    /**
     * 把一次执行结果写到磁盘（见 {@link ControlApiStore}）。
     *
     * <p>外部目录那一份（{@code /sdcard/Android/data/<pkg>/files/control-api/}）
     * 是给 shell 用的：{@code adb pull} 即可读取，不需要 root，也不需要 logcat。</p>
     */
    private static void record(Context context, int code, String json) {
        Log.i(TAG, "result=" + code + " " + json);
        ControlApiStore.recordResult(context, code, json);
    }

    /** 结果落盘目录的绝对路径（外部目录优先，shell 直接 {@code adb pull} 就能取）。 */
    private static String stateDirPath(Context context) {
        try {
            File base = context.getExternalFilesDir(null);
            if (base != null) {
                return new File(base, ControlApiStore.DIR_NAME).getAbsolutePath();
            }
        } catch (Throwable ignored) {
            // 外部目录不可用时退回私有目录
        }
        return new File(context.getFilesDir(), ControlApiStore.DIR_NAME).getAbsolutePath();
    }
}
