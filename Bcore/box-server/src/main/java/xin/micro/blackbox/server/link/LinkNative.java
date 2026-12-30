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
package xin.micro.blackbox.server.link;

import android.util.Log;

import androidx.annotation.Keep;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * 宿主 :black 进程侧 native link 的 JNI 门面（libbmlink.so）。
 *
 * <p>native 侧自己监听一个 AF_UNIX 抽象命名空间（{@code \0blackbox.link.<uid>}），
 * 任何被 {@code libvmpreload.so} 注入的进程都能注册上来 —— 包括访客用
 * {@code ProcessBuilder} 起的 {@code ls}、{@code sh}，以及 fork 出来的子进程，这些
 * 进程里根本没有 JavaVM。因此这里没有任何「把端点交给子进程」的步骤。
 *
 * <p>这一层只负责：
 * <ul>
 *   <li>把 Java 指令翻译成 native 调用（下发隐藏 so 列表 / 配置 / 自杀 / 反向调用）；</li>
 *   <li>回答 native 的两个问题：某个 pid 属于哪个虚拟应用（{@link #resolveClient}），
 *       以及这个应用该用哪套目录前缀（{@link #resolveConfig}）。native 在 socket
 *       读线程上同步调用它们，所以必须快、不能阻塞。</li>
 * </ul>
 *
 * <p>native 方法统一带 {@code native_} 前缀：Java 包装方法的签名与 native 方法一致
 * （同名同参就是重复定义），必须分成两个名字。
 */
@Keep
public final class LinkNative {

    public static final String TAG = "LinkNative";

    /**
     * native 库是否加载成功。加载失败时整条 link 功能不可用，其它功能不受影响。
     */
    private static final boolean LOADED;

    static {
        boolean loaded = false;
        try {
            System.loadLibrary("bmlink");
            loaded = true;
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "libbmlink is unavailable; the native link is disabled", e);
        }
        LOADED = loaded;
    }

    private LinkNative() {
    }

    /**
     * native 库是否加载成功。
     */
    public static boolean isLoaded() {
        return LOADED;
    }

    /**
     * 安装身份 / 配置解析器。必须在 {@link #startSocketServer()} 之前调用：第一个
     * 注册上来的进程就会立刻用到解析器。
     */
    public static boolean installResolvers() {
        if (!LOADED) {
            return false;
        }
        try {
            return native_installResolvers();
        } catch (Throwable e) {
            Log.e(TAG, "unable to install the link resolvers", e);
            return false;
        }
    }

    /**
     * 在抽象命名空间上监听。幂等。
     */
    public static boolean startSocketServer() {
        if (!LOADED) {
            return false;
        }
        try {
            return native_startSocketServer();
        } catch (Throwable e) {
            Log.e(TAG, "unable to open the link socket channel", e);
            return false;
        }
    }

    /**
     * 当前已注册的进程数。
     */
    public static int getClientCount() {
        if (!LOADED) {
            return 0;
        }
        try {
            return native_clientCount();
        } catch (Throwable e) {
            Log.e(TAG, "unable to read the link client count", e);
            return 0;
        }
    }

    /**
     * 已注册进程的快照，每项
     * {@code "pid,vpid,parentVpid,vuid,userId,packageName,processName"}。
     */
    public static List<String> getClientSnapshot() {
        if (!LOADED) {
            return Collections.emptyList();
        }
        try {
            String[] snapshot = native_clientSnapshot();
            if (snapshot == null || snapshot.length == 0) {
                return Collections.emptyList();
            }
            List<String> result = new ArrayList<>(snapshot.length);
            Collections.addAll(result, snapshot);
            return result;
        } catch (Throwable e) {
            Log.e(TAG, "unable to read the link client snapshot", e);
            return Collections.emptyList();
        }
    }

    /**
     * 下发**整份框架名单**（隐藏 / 自身 / shim / 自有目录四份表）。
     *
     * <p>这是「不再各处硬编码 so 名单」的落点：native 侧 hide / io / hook / syscall 的
     * 判断全部只查这一份（见 {@code config/framework_config.h}），注册上来的每个进程
     * 都会在注册回包里收到它。
     *
     * <p>传 {@code null} 的桶表示「这一桶不下发、保持当前值」，传空数组表示「显式清空」。
     *
     * @return 成功推送的进程数
     */
    public static int setLibrarySets(List<String> hidden, List<String> self,
                                     List<String> shim, List<String> directories) {
        if (!LOADED) {
            return 0;
        }
        try {
            return native_setLibrarySets(toArrayOrNull(hidden), toArrayOrNull(self),
                    toArrayOrNull(shim), toArrayOrNull(directories));
        } catch (Throwable e) {
            Log.e(TAG, "unable to push the framework library sets", e);
            return 0;
        }
    }

    /**
     * 下发隐藏 so 列表（整份替换）。列表项 {@code libfoo.so} / {@code libfoo} / {@code foo}
     * 等价，native 侧统一归一成短名再比对 /proc/self/maps。
     *
     * @return 成功推送的进程数
     */
    public static int setHiddenLibraries(List<String> libraries) {
        if (!LOADED) {
            return 0;
        }
        try {
            return native_setHiddenLibraries(libraries == null
                    ? new String[0] : libraries.toArray(new String[0]));
        } catch (Throwable e) {
            Log.e(TAG, "unable to push the hidden library list", e);
            return 0;
        }
    }

    /**
     * 兜底运行期配置：只有在 {@link #resolveConfig} 算不出某个进程的前缀时才用它。
     *
     * @return 成功推送的进程数
     */
    public static int setRemoteConfig(int userId, int vpid, String packageName,
                                      String internalPrefix, String externalPrefix,
                                      String hostPackage) {
        if (!LOADED) {
            return 0;
        }
        try {
            return native_setRemoteConfig(userId, vpid, packageName, internalPrefix, externalPrefix,
                    hostPackage);
        } catch (Throwable e) {
            Log.e(TAG, "unable to push the link remote config", e);
            return 0;
        }
    }

    /**
     * 要求进程自杀。{@code pid <= 0} 表示广播。
     *
     * @return 成功送达的进程数（送达不等于已经退出）
     */
    public static int quit(int pid) {
        if (!LOADED) {
            return 0;
        }
        try {
            return native_quit(pid);
        } catch (Throwable e) {
            Log.e(TAG, "unable to send the quit request", e);
            return 0;
        }
    }

    /**
     * 反向调用进程注册的 native 函数；失败返回 null。
     */
    public static byte[] invokeClient(int pid, int functionId, byte[] payload) {
        if (!LOADED) {
            return null;
        }
        try {
            return native_invokeClient(pid, functionId, payload);
        } catch (Throwable e) {
            Log.e(TAG, "unable to invoke a link function on pid " + pid, e);
            return null;
        }
    }

    /**
     * null 保持原样传下去（native 侧用它区分「不下发」与「下发空表」）。
     */
    private static String[] toArrayOrNull(List<String> values) {
        return values == null ? null : values.toArray(new String[0]);
    }

    /**
     * 关闭监听并清空注册表。
     */
    public static void release() {
        if (!LOADED) {
            return;
        }
        try {
            native_shutdown();
        } catch (Throwable e) {
            Log.w(TAG, "unable to shut down the native link", e);
        }
    }

    // ------------------------------------------------------------------
    // native 回调：由 libbmlink.so 在 socket 读线程上调用
    // ------------------------------------------------------------------

    /**
     * pid → 虚拟应用身份。native 侧用它把注册上来的进程归属到具体的虚拟应用。
     *
     * @return {@code "vuid,userId,packageName,processName"}，不属于任何虚拟应用时
     * 返回 {@code null}（native 会再沿 ppid 链找已注册的祖先）
     */
    @Keep
    public static String resolveClient(int pid) {
        return LinkEncapsulation.resolveClient(pid);
    }

    /**
     * 身份 → 运行时配置。每个虚拟应用的目录前缀不同，所以必须逐个算。
     *
     * @return {@code {internalPrefix, externalPrefix, hostPackage}}，算不出来返回 {@code null}
     */
    @Keep
    public static String[] resolveConfig(int userId, int vpid, String packageName) {
        return LinkEncapsulation.resolveConfig(userId, vpid, packageName);
    }

    /**
     * vpid → 完整 clientconfig。native 侧在注册时按这个 vpid 一次性取回身份与运行期
     * 配置，塞进注册回包下发给子进程（子进程因此不再需要一堆配置环境变量）。
     *
     * @return {@code {vpid, parentVpid, vuid, userId, packageName, processName,
     * internalPrefix, externalPrefix, hostPackage}}，vpid 不在注册表里时返回
     * {@code null}
     */
    @Keep
    public static String[] resolveByVpid(int vpid) {
        return LinkEncapsulation.resolveByVpid(vpid);
    }

    /**
     * 子孙进程登记：客户端上报的是**父进程**的 vpid（{@code exec} 继承来的
     * {@code BOX_VPID}，或 {@code fork} 继承来的父身份），它自己还没有 vpid。
     *
     * <p>实现方从子进程池里取一个空闲号、登记一条子孙记录，然后按新 vpid 返回完整
     * clientconfig —— 形态与 {@link #resolveByVpid(int)} 完全一致。
     *
     * @return 同 {@link #resolveByVpid(int)}；父 vpid 查不到或池子已满时返回 {@code null}
     */
    @Keep
    public static String[] resolveChild(int parentVpid, int pid) {
        return LinkEncapsulation.resolveChild(parentVpid, pid);
    }

    /**
     * link 会话断开：这个 pid 不再有 native 连接。
     *
     * <p>子孙进程没有 binder 记录，{@code linkToDeath} 那条路走不到它们身上，只能靠
     * 这里回收，否则子进程池会被每一条 {@code sh} 永久吃掉一格。
     */
    @Keep
    public static void onClientGone(int pid) {
        LinkEncapsulation.onClientGone(pid);
    }

    private static native boolean native_installResolvers();

    private static native boolean native_startSocketServer();

    private static native int native_clientCount();

    private static native String[] native_clientSnapshot();

    private static native int native_setLibrarySets(String[] hidden, String[] self, String[] shim,
                                                    String[] directories);

    private static native int native_setHiddenLibraries(String[] libraries);

    private static native int native_setRemoteConfig(int userId, int vpid, String packageName,
                                                     String internalPrefix, String externalPrefix,
                                                     String hostPackage);

    private static native int native_quit(int pid);

    private static native byte[] native_invokeClient(int pid, int functionId, byte[] payload);

    private static native void native_shutdown();
}
