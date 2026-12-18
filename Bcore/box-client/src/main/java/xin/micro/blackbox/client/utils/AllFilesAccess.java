package xin.micro.blackbox.client.utils;

import android.app.AppOpsManager;
import android.util.Log;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * 「所有文件访问权限」({@code MANAGE_EXTERNAL_STORAGE}) 的常量与伪造工具。
 *
 * <p>虚拟环境里的访客与宿主同 uid，包名又是访客自己的，所以无论走 appops 还是权限检查，
 * 系统对访客一律回答「未授予」：</p>
 *
 * <ul>
 *   <li>{@code Environment.isExternalStorageManager(File)}（API 30+）先问
 *       {@code AppOpsManager.checkOpNoThrow(OP_MANAGE_EXTERNAL_STORAGE, uid, pkg)}；</li>
 *   <li>只有 appops 返回 {@code MODE_DEFAULT} 时才会退到
 *       {@code Context.checkPermission(MANAGE_EXTERNAL_STORAGE, myPid(), uid)}，
 *       即 {@code IActivityManager.checkPermissionForDevice}；</li>
 *   <li>{@code StorageManager} 的 {@code checkExternalStoragePermissionAndAppOp} 走
 *       {@code noteOpNoThrow}，同样要 {@code MODE_ALLOWED} 才放行；</li>
 *   <li>装包信息侧的 {@code PackageManager.checkPermission(perm, pkg)} 走
 *       {@code IPermissionManager.checkPermission}。</li>
 * </ul>
 *
 * <p>因此要让 MT 管理器这类 App「认为」自己已经拿到 All files access，必须把上面几条路径
 * 全部改写成已授予；本类只放常量与反射构造，具体 hook 见
 * {@code hook/base/AllFilesAccessAppOpHook} 与 {@code hook/base/AllFilesAccessPermissionHook}。</p>
 */
public final class AllFilesAccess {

    private static final String TAG = "AllFilesAccess";

    /**
     * {@code AppOpsManager.OP_MANAGE_EXTERNAL_STORAGE} 的数值。该常量是 {@code @hide}，
     * 由 {@code AppProtoEnums.APP_OP_MANAGE_EXTERNAL_STORAGE} 定义，AOSP 里恒为 92
     * （{@code FrameworkStatsLog} 里也是 92）。
     * <b>注意</b>：这个 op 是 Android 11 (R) 才加的，R 之前 92 号是别的 op，
     * 所以所有按 op 号放行的地方都必须先过 {@link #isSupported()}。
     */
    public static final int OP_MANAGE_EXTERNAL_STORAGE = 92;

    /**
     * {@code android.Manifest.permission.MANAGE_EXTERNAL_STORAGE} 的字面量。
     */
    public static final String PERMISSION = "android.permission.MANAGE_EXTERNAL_STORAGE";

    private static Constructor<?> syncNotedAppOpCtor;
    private static boolean syncNotedAppOpCtorResolved;

    private AllFilesAccess() {
    }

    /**
     * 「所有文件访问」自 Android 11 起才有，早于 R 的 op 号不能按 92 放行。
     */
    public static boolean isSupported() {
        return BuildCompat.isR();
    }

    /**
     * @param args  被 hook 的 binder 方法实参
     * @param index {@code op} 参数在 args 里的下标（checkOperation/noteOperation 是 0，
     *              startOperation/finishOperation 是 1）
     */
    public static boolean isManageExternalStorageOp(Object[] args, int index) {
        if (!isSupported() || args == null || index < 0 || index >= args.length) {
            return false;
        }
        Object value = args[index];
        return value instanceof Integer && (Integer) value == OP_MANAGE_EXTERNAL_STORAGE;
    }

    /**
     * 参数里是否出现了「所有文件访问」这个权限名。
     *
     * <p>刻意扫全部 String 参数而不是写死下标：{@code IPermissionManager} 的
     * {@code checkPermission(pkg, perm, deviceId, userId)} 与
     * {@code checkUidPermission(uid, perm, deviceId)} 在厂商 ROM 上参数顺序并不稳定，
     * 而权限名本身唯一，扫串最稳。</p>
     */
    public static boolean hasManageExternalStoragePermission(Object[] args) {
        if (args == null) {
            return false;
        }
        for (Object arg : args) {
            if (PERMISSION.equals(arg)) {
                return true;
            }
        }
        return false;
    }

    /**
     * 构造一个 {@code android.app.SyncNotedAppOp}，供 {@code IAppOpsService} 里返回
     * {@code SyncNotedAppOp}（而不是 int）的入口使用：{@code noteOperation*}、
     * {@code startOperation*}、{@code noteProxyOperation*}。
     *
     * <p>框架立刻会读 {@code syncOp.getOpMode()}，所以返回 null 会直接把访客的调用栈打断 ——
     * 调用方拿不到实例时必须回退到真实实现。</p>
     *
     * @return 构造失败时返回 null
     */
    public static Object newSyncNotedAppOp(int opMode, int opCode, String attributionTag,
                                           String packageName) {
        if (!isSupported()) {
            return null;
        }
        try {
            Class<?> cls = Class.forName("android.app.SyncNotedAppOp");
            Constructor<?> ctor = resolveSyncNotedAppOpCtor(cls);
            if (ctor != null) {
                return ctor.newInstance(opMode, opCode, attributionTag, packageName);
            }
            // 兜底：公开构造只有 (opCode, attributionTag)，造好后再把 mode / 包名改掉。
            // 这个构造默认写的是 MODE_IGNORED，改不掉就必须放弃 —— 返回一个 mode 错误的实例
            // 比返回 null 更糟：调用方会把它当成「已拒绝」而不是回退到真实实现。
            Constructor<?> publicCtor = cls.getDeclaredConstructor(int.class, String.class);
            publicCtor.setAccessible(true);
            Object op = publicCtor.newInstance(opCode, attributionTag);
            if (!setField(cls, op, "mOpMode", opMode)) {
                return null;
            }
            if (packageName != null) {
                setField(cls, op, "mPackageName", packageName);
            }
            return op;
        } catch (Throwable t) {
            Log.w(TAG, "newSyncNotedAppOp failed: " + t);
            return null;
        }
    }

    /**
     * {@link #newSyncNotedAppOp} 的「已允许」快捷方式。
     */
    public static Object newAllowedSyncNotedAppOp(int opCode, String attributionTag,
                                                  String packageName) {
        return newSyncNotedAppOp(AppOpsManager.MODE_ALLOWED, opCode, attributionTag, packageName);
    }

    private static Constructor<?> resolveSyncNotedAppOpCtor(Class<?> cls) {
        if (!syncNotedAppOpCtorResolved) {
            syncNotedAppOpCtorResolved = true;
            try {
                syncNotedAppOpCtor = cls.getDeclaredConstructor(
                        int.class, int.class, String.class, String.class);
                syncNotedAppOpCtor.setAccessible(true);
            } catch (Throwable t) {
                Log.d(TAG, "SyncNotedAppOp(int,int,String,String) unavailable: " + t);
            }
        }
        return syncNotedAppOpCtor;
    }

    private static boolean setField(Class<?> cls, Object target, String name, Object value) {
        try {
            Field field = cls.getDeclaredField(name);
            field.setAccessible(true);
            field.set(target, value);
            return true;
        } catch (Throwable t) {
            Log.d(TAG, "cannot set SyncNotedAppOp." + name + ": " + t);
            return false;
        }
    }

    /**
     * 关掉本进程里所有会「记住」权限/appop 结果的缓存。
     *
     * <p>访客与宿主共用同一个进程、同一个 uid，缓存键不带包名（appops）或只带包名
     * （{@code checkPackageNamePermission}），一旦在 hook 生效前写入了 DENIED，
     * 后面的放行就永远读不到。这三个方法都是 {@code @hide}，老 ROM 上没有，
     * 失败时静默跳过即可。</p>
     */
    public static void disableFrameworkCaches() {
        if (!isSupported()) {
            return;
        }
        invokeStatic("android.permission.PermissionManager", "disablePermissionCache");
        invokeStatic("android.permission.PermissionManager", "disablePackageNamePermissionCache");
        invokeStatic("android.app.AppOpsManager", "disableAppOpModeCache");
    }

    private static void invokeStatic(String className, String methodName) {
        try {
            Class<?> cls = Class.forName(className);
            Method method = cls.getDeclaredMethod(methodName);
            method.setAccessible(true);
            method.invoke(null);
            Log.d(TAG, className + "#" + methodName + " ok");
        } catch (Throwable t) {
            Log.d(TAG, className + "#" + methodName + " unavailable: " + t);
        }
    }
}
