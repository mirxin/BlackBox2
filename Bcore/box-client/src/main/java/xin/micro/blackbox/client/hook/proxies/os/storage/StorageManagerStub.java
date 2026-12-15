package xin.micro.blackbox.client.hook.proxies.os.storage;

import android.os.Process;
import android.util.Log;

import java.io.File;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BStorageManager;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * {@code mount} 服务的 hook（{@code ServiceManager} 名 {@code mount}），走 native binder 拦截。
 *
 * <p>两个入口：</p>
 * <ul>
 *   <li>{@code getVolumeList}：如实给访客返回 BlackBox 自己的存储卷列表（宿主 + 虚拟卷），
 *       绝不落到真实 {@code StorageManagerService}（那里按 uid/包名判定，访客包名必然查不到）；</li>
 *   <li>{@code mkdirs}：<b>本地</b>直接创建目录，不透传 —— 真实服务会按上一级目录的归属做
 *       权限校验，访客路径在它眼里属于宿主，返回 false 会让应用认为「沙箱不可用」。</li>
 * </ul>
 *
 * <h3>接口描述符按版本分叉</h3>
 * <p>{@code mount} 后面的 binder 在 Oreo 前后是两个不同的接口：</p>
 * <ul>
 *   <li>Oreo+：{@code android.os.storage.IStorageManager}；</li>
 *   <li>更早：{@code android.os.storage.IMountService}。</li>
 * </ul>
 * <p>所以这里按 {@link BuildCompat#isOreo()} 选描述符，与旧实现的 {@code getWho()} 分叉一致。
 * 两个描述符都要能解析成接口类；解析不到就跳过（不抛）。</p>
 *
 * <h3>与旧实现的差异</h3>
 * <ul>
 *   <li>不再继承 {@code BinderInvocationStub}，不再 {@code replaceSystemService("mount")}。</li>
 *   <li>{@code getVolumeList} 旧实现是「截断，直接返回本地算出的列表」；{@code mkdirs} 旧实现
 *       也是「截断，本地建目录」，只有参数形态对不上时 {@code method.invoke} 放行。
 *       新模型下「放行」= {@code beforeHook} 返回 null 且不声明 {@code returnsNullResult()}。</li>
 * </ul>
 */
public final class StorageManagerStub {

    private static final String TAG = "StorageManagerStub";

    /** Oreo+ 的接口。 */
    private static final String DESCRIPTOR_STORAGE = "android.os.storage.IStorageManager";
    /** Oreo 之前的接口。 */
    private static final String DESCRIPTOR_MOUNT = "android.os.storage.IMountService";
    /** 服务名。 */
    private static final String SERVICE = "mount";

    private StorageManagerStub() {
    }

    public static void register() {
        final String descriptor = BuildCompat.isOreo() ? DESCRIPTOR_STORAGE : DESCRIPTOR_MOUNT;
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            Log.w(TAG, descriptor + " unavailable; mount hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            put(hooks, interfaceClass, "getVolumeList", new GetVolumeListHook());
            put(hooks, interfaceClass, "mkdirs", new MkdirsHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register mount hooks", t);
        }
    }

    /** 只在接口确实声明了该方法时登记。 */
    private static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                            String name, BinderMethodHook hook) {
        if (find(interfaceClass, name) == null) {
            Log.i(TAG, "interface has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    private static Method find(Class<?> interfaceClass, String name) {
        for (Method method : interfaceClass.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    /**
     * {@code StorageVolume[] getVolumeList(int uid, String packageName, int flags)}。
     *
     * <p>恒由 BlackBox 自己的存储服务回答，绝不落到真实 {@code StorageManagerService}。</p>
     */
    static final class GetVolumeListHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 3) {
                return BStorageManager.get().getVolumeList(
                        Process.myUid(), null, 0, BClient.getUserId());
            }
            final int uid = args[0] instanceof Integer ? (Integer) args[0] : Process.myUid();
            final String packageName = args[1] instanceof String ? (String) args[1] : null;
            final int flags = args[2] instanceof Integer ? (Integer) args[2] : 0;
            return BStorageManager.get().getVolumeList(uid, packageName, flags,
                    BClient.getUserId());
        }
    }

    /**
     * {@code void mkdirs(String callingPkg, String path)}（Oreo+）。
     *
     * <p>关键：<b>不要</b>透传到 system_server，直接在 app 进程本地创建。真实服务会按目录归属
     * 做权限校验，访客的沙箱路径在它眼里属于宿主，一律返回 false，应用会认为外部存储不可用。</p>
     *
     * <p>Oreo 之前 {@code IMountService} 上同名方法的参数是 {@code (String path)} 一个；
     * 所以这里按「最后一个 String 参数是 path」取值，两种形态都覆盖。</p>
     */
    static final class MkdirsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final String path = lastString(args);
            if (path == null) {
                // 参数形态对不上：不截断，让 native 原样转发（与旧实现的 method.invoke 等价）。
                return null;
            }
            final File dir = new File(path);
            if (dir.exists()) {
                return null;
            }
            try {
                dir.mkdirs();
            } catch (Throwable t) {
                Log.w(TAG, "mkdirs failed: " + path, t);
            }
            // void 方法：返回 null 必须配 returnsNullResult()==true 才算截断 —— 但注意
            // 上面的「参数形态对不上」那条路要真的放行，所以这里用 ThreadLocal 区分。
            handled.set(Boolean.TRUE);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // beforeHook 与 returnsNullResult 在 dispatch 里是同线程紧邻调用，ThreadLocal
            // 传状态成立；用完即 remove，避免 binder 线程池复用带来残留。
            final Boolean hit = handled.get();
            handled.remove();
            return Boolean.TRUE.equals(hit);
        }

        private final ThreadLocal<Boolean> handled = new ThreadLocal<>();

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
    }
}
