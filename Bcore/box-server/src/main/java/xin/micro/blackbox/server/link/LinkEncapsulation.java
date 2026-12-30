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

import android.text.TextUtils;
import android.util.Log;

import androidx.annotation.Keep;

import java.io.File;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.ProcessRecord;
import xin.micro.blackbox.server.ServiceCore;

/**
 * 宿主 :black 进程侧的 link 管理器。
 *
 * <p>native 侧自己监听一个 AF_UNIX 抽象命名空间（地址只由 uid 推导，不需要任何环境
 * 变量），任何被 {@code libvmpreload.so} 注入的进程都能注册上来：
 *
 * <ul>
 *   <li>有 ART 的访客进程，以及 {@code ProcessBuilder} 起的 {@code ls}、{@code sh}、
 *       fork 出来的子进程 —— 它们里面根本没有 JavaVM，所以「注册」这件事完全不需要
 *       客户端 Java 代码配合；</li>
 *   <li>这些进程的身份由本类回答（{@link #resolveClient(int)} → 内部走
 *       {@code BProcessManager.findProcessByPid}），目录前缀由 {@link #resolveConfig}
 *       按虚拟应用现算。</li>
 * </ul>
 *
 * <p>之后宿主可以随时 {@link #quit(int)} / {@link #setHiddenLibraries(List)} /
 * {@link #invokeClient}，不需要子进程配合。所有方法都是「尽力而为」：link 不可用时
 * 返回 0 / null / false，调用方不需要额外判断。
 */
// in face, it just a native encapsulation
@Keep
public final class LinkEncapsulation {

    public static final String TAG = "LinkManager";

    /**
     * 框架自有 native 制品的**权威名单**。native 侧不再有任何硬编码副本：hide 的
     * /proc/self/maps 过滤与 dl_iterate_phdr 过滤、io 的 exec 解包表、PLT 后端的
     * 「不给自己打补丁」忽略表、syscall 的访客 so 判定，全部只查这一份（native 侧落在
     * {@code config/framework_config}，见那边的注释）。
     *
     * <p>新增/删除注入库时**只改这里**，然后重新编译 —— 老版本 native 里的兜底表只是
     * 「service 还没连上时」的应急名单，不再需要同步维护。
     */
    // 需要从 /proc/self/maps 与 dl_iterate_phdr 视图里藏掉的库（短名：无 lib 前缀、无 .so）。
    //
    // shadowhook_nothing 也在内：它是 libshadowhook 初始化时按名 dlopen 的探测库
    // （见 hook/shadowhook/shadowhook_backend.cpp），会真实载入本进程，所以要一起伪装。
    // bmlink 只存在于宿主 :black，但列上不会有副作用（访客进程里根本不会载入）。
    private static final List<String> HIDDEN_LIBRARIES = Collections.unmodifiableList(Arrays.asList(
            "vmcore", "vmpreload", "lzma", "dobby", "lsplant", "bytehook", "shadowhook",
            "shadowhook_nothing", "lsplt", "bmlink"));

    // 框架自己注入的库（so 全名）：PLT 后端不给它们打补丁、syscall 不把它们当访客 so。
    private static final List<String> SELF_LIBRARIES = Collections.unmodifiableList(Arrays.asList(
            "libvmcore.so", "libvmpreload.so", "libdobby.so", "liblsplant.so", "liblzma.so",
            "libbytehook.so", "libshadowhook.so", "libshadowhook_nothing.so", "liblsplt.so"));

    // 需要从 APK 解包到 <私有目录>/files/.shim 的库（so 全名）。
    // 四个 hook 库都列上，不能按当前后端配置裁剪：它们全部链进 libvmpreload.so 的
    // DT_NEEDED，缺一个 LD_PRELOAD 解析失败（访客进程 exit 127）。
    // libbytehook.so 的 DT_NEEDED 里有 libshadowhook.so，两个必须落在同一目录；
    // libshadowhook_nothing.so 是 libshadowhook 初始化时按名 dlopen 的探测库，解不出来
    // PLT 腿整体不可用。
    private static final List<String> SHIM_LIBRARIES = Collections.unmodifiableList(Arrays.asList(
            "libvmpreload.so", "libdobby.so", "libbytehook.so", "libshadowhook.so",
            "libshadowhook_nothing.so", "liblsplt.so", "libc++_shared.so"));

    // 框架自有目录（按子串匹配）：插件缓存 / 虚拟系统镜像 / 访客 shim。
    private static final List<String> OWNED_DIRECTORIES = Collections.unmodifiableList(Arrays.asList(
            "/virtual/cache/", "/virtual/system/", "/files/.shim/"));

    private static volatile boolean initialized = false;

    private LinkEncapsulation() {
    }

    /**
     * 在服务进程里初始化。其它进程调用无效（注册表只属于 :black）。
     *
     * <p>幂等；失败只打日志，绝不抛出 —— 它会在进程启动的关键路径上被调用。
     */
    public static void init() {
        if (initialized) {
            return;
        }
        synchronized (LinkEncapsulation.class) {
            if (initialized) {
                return;
            }
            if (!LinkNative.isLoaded()) {
                Log.w(TAG, "the native link is unavailable on this device");
                return;
            }

            // 解析器必须先装：第一个注册上来的进程就会立刻用它。
            if (!LinkNative.installResolvers()) {
                Log.w(TAG, "unable to install the link resolvers; "
                        + "clients will only fall back to the chain of parent processes");
            }

            // 整份名单一次下发：之后注册的进程会在注册回包里直接收到它，不需要额外
            // 再推一次。这也是 native 侧唯一的名单来源（见 HIDDEN_LIBRARIES 的注释）。
            pushLibrarySets();

            final boolean socketReady = LinkNative.startSocketServer();
            if (!socketReady) {
                Log.w(TAG, "unable to open the link socket channel");
                return;
            }

            // 把宿主的公共配置也发一份下去：之后每个进程在注册回包里拿到的仍然是
            // 按它自己的 ProcessRecord 现算的版本，这里这份是解析器算不出来时的兜底，
            // 同时也是「运行期改配置」这条路的入口（改完再调 setRemoteConfig 即可）。
            pushDefaultConfig();

            initialized = true;
            Log.i(TAG, "the native link service is ready");
        }
    }

    /**
     * 把 {@link #HIDDEN_LIBRARIES} 一族下发给 native。幂等，失败只打日志。
     *
     * @return 成功推送的进程数
     */
    public static int pushLibrarySets() {
        return LinkNative.setLibrarySets(HIDDEN_LIBRARIES, SELF_LIBRARIES, SHIM_LIBRARIES,
                OWNED_DIRECTORIES);
    }

    /**
     * 当前生效的隐藏名单（只读）。native 侧下发失败时可据此诊断。
     */
    public static List<String> getDefaultHiddenLibraries() {
        return HIDDEN_LIBRARIES;
    }

    /**
     * 把宿主当前的公共配置推给所有已注册进程（解析器算不出时的兜底值）。
     */
    private static void pushDefaultConfig() {
        try {
            File internal = BEnvironmentX.getVirtualRoot();
            File external = BEnvironmentX.getExternalVirtualRoot();
            String hostPackage = ServiceCore.getInstance().getHostPackageName();
            if (internal == null || external == null || TextUtils.isEmpty(hostPackage)) {
                return;
            }
            LinkNative.setRemoteConfig(0, 0, null, internal.getAbsolutePath(),
                    external.getAbsolutePath(), hostPackage);
        } catch (Throwable e) {
            Log.w(TAG, "unable to push the default link config", e);
        }
    }

    public static boolean isReady() {
        return initialized;
    }

    /**
     * 当前已注册的进程数。
     */
    public static int getClientCount() {
        return LinkNative.getClientCount();
    }

    /**
     * 已注册进程的快照
     * （{@code "pid,vpid,parentVpid,vuid,userId,packageName,processName"}）。
     */
    public static List<String> getClientSnapshot() {
        return LinkNative.getClientSnapshot();
    }

    /**
     * 下发隐藏 so 列表。列表项 {@code libfoo.so} / {@code libfoo} / {@code foo} 等价。
     *
     * @return 成功推送的进程数
     */
    public static int setHiddenLibraries(List<String> libraries) {
        return LinkNative.setHiddenLibraries(libraries);
    }

    /**
     * 下发隐藏 so 列表的变参形式。
     *
     * <p>注意这是「整份替换」而不是追加：native 侧的名单是一份完整快照，子进程收到
     * 之后用它过滤 /proc/self/maps。传空数组表示清空名单。需要保留内置名单时请显式
     * 把它一起传进来。
     */
    public static int setHiddenLibraries(String... libraries) {
        if (libraries == null) {
            return 0;
        }
        return LinkNative.setHiddenLibraries(Arrays.asList(libraries));
    }

    /**
     * 下发兜底运行期配置。正常情况下每个进程的前缀由 {@link #resolveConfig} 现算，
     * 这里只在算不出来时使用。
     *
     * @return 成功推送的进程数
     */
    public static int setRemoteConfig(int userId, int vpid, String packageName,
                                      String internalPrefix, String externalPrefix,
                                      String hostPackage) {
        return LinkNative.setRemoteConfig(userId, vpid, packageName, internalPrefix,
                externalPrefix, hostPackage);
    }

    /**
     * 要求进程自杀。
     *
     * <p>与 {@link ProcessRecord#kill()} 的区别：那条路要用 {@code Process.killProcess}
     * 直杀 pid（依赖 uid 相同），本方法让子进程自己走 native 退出流程。
     *
     * @param pid 目标 pid；{@code <= 0} 广播给所有已注册进程
     * @return 成功送达的进程数
     */
    public static int quit(int pid) {
        return LinkNative.quit(pid);
    }

    /**
     * 广播自杀请求给所有已注册进程。
     */
    public static int quitAll() {
        return LinkNative.quit(0);
    }

    /**
     * 反向调用进程注册的 native 函数；失败或没回包时返回 null。
     */
    public static byte[] invokeClient(int pid, int functionId, byte[] payload) {
        return LinkNative.invokeClient(pid, functionId, payload);
    }

    /**
     * 进程退出前调用。
     */
    public static void release() {
        if (!initialized) {
            return;
        }
        LinkNative.release();
        initialized = false;
    }

    // ------------------------------------------------------------------
    // native 回调（libbmlink.so 在 socket 读线程上同步调用，必须快）
    // ------------------------------------------------------------------

    /**
     * pid → 虚拟应用身份。
     *
     * <p>注册表里已经有这个进程的 {@link ProcessRecord} 时直接用它；否则返回 null，
     * native 侧会退回到「客户端自报」再退回到「沿 ppid 链找已注册的祖先」—— 后者
     * 覆盖了 exec 出来的 {@code ls} / {@code sh} 与 fork 出来的子进程。
     *
     * @return {@code "vuid,userId,packageName,processName"} 或 null
     */
    @Keep
    public static String resolveClient(int pid) {
        if (pid <= 0) {
            return null;
        }
        final ProcessRecord record;
        try {
            record = BProcessManager.get().findProcessByPid(pid);
        } catch (Throwable e) {
            Log.w(TAG, "unable to look up pid " + pid, e);
            return null;
        }
        if (record == null || record.info == null) {
            return null;
        }
        // 逗号分隔的四段，native 侧手工切（这几个字段不会带逗号）。
        return record.vuid + "," + record.userId + "," + safe(record.info.packageName) + ","
                + safe(record.processName);
    }

    /**
     * 身份 → 运行期配置。
     *
     * <p>目录前缀是整个虚拟树的公共值（{@link BEnvironmentX#getVirtualRoot()} 等），
     * 与虚拟应用无关，所以这里不按 userId/vpid 拼路径，只把它们原样带回去，让子进程
     * 的 io 层刷新它的 user id 与 vpid 快照。
     *
     * @return {@code {internalPrefix, externalPrefix, hostPackage}} 或 null
     */
    @Keep
    public static String[] resolveConfig(int userId, int vpid, String packageName) {
        try {
            File internal = BEnvironmentX.getVirtualRoot();
            File external = BEnvironmentX.getExternalVirtualRoot();
            if (internal == null || external == null) {
                return null;
            }
            String hostPackage = ServiceCore.getInstance().getHostPackageName();
            if (TextUtils.isEmpty(hostPackage)) {
                return null;
            }
            return new String[]{
                    internal.getAbsolutePath(),
                    external.getAbsolutePath(),
                    hostPackage
            };
        } catch (Throwable e) {
            Log.w(TAG, "unable to compute the link config for " + packageName, e);
            return null;
        }
    }

    /**
     * vpid → 完整 clientconfig（身份 + 运行期配置）。
     *
     * <p>这是新注册协议的主路径：native 子进程只上报一个 vpid，这里按 vpid 查出
     * {@link ProcessRecord}，把 identity 与目录前缀一次打包发回去。</p>
     *
     * @return {@code {vpid, parentVpid, vuid, userId, packageName, processName,
     * internalPrefix, externalPrefix, hostPackage}}；vpid 不在进程表里时返回
     * {@code null}
     */
    @Keep
    public static String[] resolveByVpid(int vpid) {
        if (vpid < 0) {
            return null;
        }
        final ProcessRecord record;
        try {
            record = BProcessManager.get().findProcessByVpid(vpid);
        } catch (Throwable e) {
            Log.w(TAG, "unable to look up vpid " + vpid, e);
            return null;
        }
        if (record == null || record.info == null) {
            return null;
        }
        try {
            File internal = BEnvironmentX.getVirtualRoot();
            File external = BEnvironmentX.getExternalVirtualRoot();
            String hostPackage = ServiceCore.getInstance().getHostPackageName();
            if (internal == null || external == null || TextUtils.isEmpty(hostPackage)) {
                return null;
            }
            return new String[]{
                    String.valueOf(record.vpid),
                    String.valueOf(record.parentVpid),
                    String.valueOf(record.vuid),
                    String.valueOf(record.userId),
                    safe(record.info.packageName),
                    safe(record.processName),
                    internal.getAbsolutePath(),
                    external.getAbsolutePath(),
                    hostPackage
            };
        } catch (Throwable e) {
            Log.w(TAG, "unable to compute the link config for vpid " + vpid, e);
            return null;
        }
    }

    /**
     * 子孙进程登记：native 侧注册时只报了**父进程**的 vpid。
     *
     * <p>这是「自 vmpreload 来的进程会提供父 vpid」那份契约的服务端实现：由
     * {@link BProcessManager#createChildProcess(int, int)} 从子进程池里取一个空闲号、
     * 登记一条子孙记录，再按新 vpid 返回完整 clientconfig。
     *
     * <p>与 {@link #resolveByVpid(int)} 的返回形态完全一致，因为两个回调在 native 侧
     * 共用一个解析器。
     *
     * @param parentVpid 父进程的 vpid（客户端上报）
     * @param pid        子进程的真实 pid（SO_PEERCRED，内核可信）
     * @return 同 {@link #resolveByVpid(int)}；父 vpid 查不到或池子已满时返回 {@code null}
     */
    @Keep
    public static String[] resolveChild(int parentVpid, int pid) {
        final ProcessRecord record;
        try {
            record = BProcessManager.get().createChildProcess(parentVpid, pid);
        } catch (Throwable e) {
            Log.w(TAG, "unable to register the child pid " + pid + " of vpid " + parentVpid, e);
            return null;
        }
        if (record == null) {
            return null;
        }
        return resolveByVpid(record.vpid);
    }

    /**
     * link 会话断开：回收这个 pid 的子孙记录（虚拟应用主进程由 binder 死亡回调负责）。
     */
    @Keep
    public static void onClientGone(int pid) {
        try {
            BProcessManager.get().onLinkClientGone(pid);
        } catch (Throwable e) {
            Log.w(TAG, "unable to reclaim the child records of pid " + pid, e);
        }
    }

    private static String safe(String value) {
        return value == null ? "" : value;
    }
}
