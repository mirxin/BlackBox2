package com.blackbox.plugin.xposed.loader;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

import dalvik.system.DexClassLoader;

/**
 * 模块专用的类加载器：<b>对模块自己的类走「子优先」，对框架/系统类走「父优先」</b>。
 *
 * <h3>为什么不能直接用 DexClassLoader</h3>
 * <p>{@link DexClassLoader} 是标准的 parent-first：只要父加载器里有同名类，就一定用父的。
 * 而模块 APK 通常自带一份打了 R8 的依赖（最常见的就是 Kotlin 标准库），这些类的
 * <b>成员名被各自混淆过</b>。一旦父加载器（宿主 APK）里也有同名类，模块就会拿宿主的
 * 版本去调自己的调用点，直接崩：</p>
 * <pre>
 *   NoSuchMethodError: No static method e(Ljava/lang/Object;Ljava/lang/String;)V
 *       in class Lkotlin/jvm/internal/Intrinsics;
 *       (declaration of 'kotlin.jvm.internal.Intrinsics' appears in .../base.apk)
 * </pre>
 * <p>真机上这就是「模块加载成功、但 initZygote / handleLoadPackage 立刻抛异常」
 * 的元凶。真实 Xposed 里模块的 PathClassLoader 父加载器是 boot classloader，
 * 自然不存在这种遮蔽。</p>
 *
 * <h3>实现</h3>
 * <p>{@link #loadClass} 的判定顺序：</p>
 * <ol>
 *   <li>命中 {@link #PARENT_FIRST_PREFIXES} → 直接用父加载器（框架 ABI 与系统类<b>必须</b>
 *       由我们提供，否则 hook 状态会分裂到模块自带的 {@code XposedBridge} 上）；</li>
 *   <li>否则先 {@link #findClass}（= 模块自己的 dex），找到就用；</li>
 *   <li>找不到再退回父加载器（模块没打包的依赖仍然能用宿主的）。</li>
 * </ol>
 *
 * <p>并发：用<b>按类名分片</b>的锁（{@code LOAD_LOCKS}），不是
 * {@code getClassLoadingLock(name)}（libcore 私有、android.jar 里没有，直接编译失败），
 * 也不是 {@code synchronized(this)}（加载 A 时可能触发加载 B，全局锁会互等）。
 * 锁内先 {@code findLoadedClass} 再 {@code findClass}，保证同一个类名只解析一次。</p>
 */
public final class XposedModuleClassLoader extends DexClassLoader {

    /**
     * 这些前缀<b>永远父优先</b>。
     *
     * <ul>
     *   <li>{@code de.robv.android.xposed.} —— 模块 API 必须用框架这份。老模块常自带
     *       完整的 {@code XposedBridge}，若让模块的版本生效，{@code hookMethod} 会记到它自己
     *       的静态表里，框架完全看不到，hook 静默失效；</li>
     *   <li>{@code xin.micro.blackbox.} —— 宿主框架自己的类（插件 ABI、lsplant …）；</li>
     *   <li>{@code com.blackbox.plugin.xposed.} —— 本插件（框架实现）自己的类；</li>
     *   <li>{@code java. / javax.} —— 有 JVM 保证，不允许被模块覆盖；</li>
     *   <li>{@code android. / dalvik. / com.android. / sun. / org.apache.http.} —— 系统类，
     *       由 boot classloader 提供；模块里同名的是编译期桩。</li>
     * </ul>
     */
    private static final String[] PARENT_FIRST_PREFIXES = {
            "de.robv.android.xposed.",
            "xin.micro.blackbox.",
            "com.blackbox.plugin.xposed.",
            "java.",
            "javax.",
            "android.",
            "dalvik.",
            "com.android.",
            "sun.",
            "sunw.",
            "org.apache.http.",
            "org.w3c.",
            "org.xml.",
            "org.json.",
    };

    /**
     * 按类名分片的锁（{@value #LOCK_STRIPES} 把）。
     *
     * <p>不能用 {@code getClassLoadingLock(name)}：那是 libcore 的
     * bootclasspath-only 方法，**android.jar 里没有**，编译期就找不到符号。
     * 也不能用 {@code synchronized(this)}：加载 A 的过程中可能触发加载 B，
     * 全局锁会让两个线程互等（真实的 ART 里类加载可以嵌套）。
     * 分片锁既不随类数量增长，又能让不同类名的加载并行。</p>
     */
    private static final int LOCK_STRIPES = 16;

    private static final Object[] LOAD_LOCKS = new Object[LOCK_STRIPES];

    static {
        for (int i = 0; i < LOCK_STRIPES; i++) {
            LOAD_LOCKS[i] = new Object();
        }
    }

    private final List<String> dexPaths;
    /** 本加载器从模块 dex 命中的类数 / 回退到宿主的类数（只计数，不逐条打日志）。 */
    private int fromModuleCount;
    private int fromParentCount;

    public XposedModuleClassLoader(String dexPath, String optimizedDirectory,
                                   String librarySearchPath, ClassLoader parent) {
        super(dexPath, optimizedDirectory, librarySearchPath, parent);
        // 只用于日志：想知道一个类到底来自模块还是宿主时很有用
        this.dexPaths = new ArrayList<>();
        for (String path : dexPath.split(File.pathSeparator)) {
            if (!path.isEmpty()) {
                dexPaths.add(path);
            }
        }
    }

    @Override
    protected Class<?> loadClass(String name, boolean resolve) throws ClassNotFoundException {
        // 1) 框架 API / 系统类：一律父优先
        if (isParentFirst(name)) {
            return super.loadClass(name, resolve);
        }

        // 2) 模块自己的类：先查自己的 dex。
        // 用分片锁（见 LOAD_LOCKS 的注释）：既避开 android.jar 里不存在的
        // getClassLoadingLock，也避开 synchronized(this) 的全局串行。
        synchronized (lockFor(name)) {
            Class<?> loaded = findLoadedClass(name);
            if (loaded == null) {
                try {
                    loaded = findClass(name);
                    if (loaded != null) {
                        fromModuleCount++;
                    }
                } catch (ClassNotFoundException ignored) {
                    // 模块里没有：退回父加载器（宿主依赖照常可用）
                    loaded = null;
                }
            }
            if (loaded != null) {
                if (resolve) {
                    resolveClass(loaded);
                }
                return loaded;
            }
        }

        // 3) 回退：宿主 / boot classloader
        Class<?> fromParent = super.loadClass(name, resolve);
        if (fromParent != null) {
            fromParentCount++;
        }
        return fromParent;
    }

    /** 类名 → 分片锁。用 hash 取模，同一类名永远落在同一把锁上。 */
    private static Object lockFor(String className) {
        int hash = className == null ? 0 : className.hashCode();
        // 负数取模会得到负数，先抹掉符号位
        int index = (hash & 0x7fffffff) % LOCK_STRIPES;
        return LOAD_LOCKS[index];
    }

    private static boolean isParentFirst(String className) {
        for (String prefix : PARENT_FIRST_PREFIXES) {
            if (className.startsWith(prefix)) {
                return true;
            }
        }
        return false;
    }

    /** 仅用于日志 / 诊断：本加载器持有的 dex 路径。 */
    public List<String> getDexPaths() {
        return dexPaths;
    }

    /**
     * 统计摘要：{@code "模块 dex 命中 1204 个类，回退宿主 37 个"}。
     *
     * <p><b>刻意不逐类打日志</b>：模块一启动会加载成千上万个类（okhttp / fastjson /
     * compose …），一行一个类会把 logcat 淹掉，真正的错误反而找不到。</p>
     */
    public String getSummary() {
        return "模块 dex 命中 " + fromModuleCount + " 个类，回退宿主 " + fromParentCount + " 个";
    }
}
