package xin.micro.blackbox.client.hook;

import android.os.Parcel;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.VMCore;

/**
 * 「接口描述符 → (事务号 → 处理方法)」的登记表，native binder 拦截的 Java 半边。
 *
 * <p>native 侧（{@code box_binder_registry.c}）只认描述符字符串，命中后回调
 * {@link NativeBinderInterceptor#onTransact}；本类负责把事务号翻译成 AIDL 方法并在本地完成
 * 解码 / 跑 hook / 写回复。</p>
 *
 * <p><b>没有未命中转发的能力</b>：本类拿不到目标 binder，未认领的事务一律返回
 * {@link NativeBinderInterceptor#NOT_HANDLED}，由 native 原样转发。由此有两条设计约束，
 * 迁接口过来时必须知道：</p>
 *
 * <ul>
 *   <li><b>不能靠改 {@code args} 影响转发</b>：转发送出的是调用方的原始 Parcel，
 *       {@code dispatch} 里拿到的 {@code Object[]} 只是解码出来的副本。需要「带改写后的
 *       参数再问一次」的 hook，必须自己调真实服务（见下一条）。</li>
 *   <li><b>「先取真实结果再加工」可以做到</b>：{@code binder_hook.c} 对「同一描述符已在
 *       本线程处理中」的嵌套调用会直通给系统服务（重入守卫），所以 hook 在
 *       {@code beforeHook} 里用 {@code ServiceManager} 取真实 binder 再调一次，拿到的就是
 *       真实结果，合并后作为本次事务的返回值 —— 不需要 afterHook。{@code dispatch} 本身
 *       不提供这个入口，也不应该提供：那需要持有目标 binder 并重编码事务，等于把转发
 *       逻辑做两遍。</li>
 * </ul>
 */
public final class NativeBinderRegistry {
    private static final String TAG = "NativeBinderRegistry";

    /**
     * 定长数组，读侧无锁 —— 与 native 那张表同构。
     *
     * <p>{@code dispatch} 跑在 binder 线程上，每一笔被拦的事务都要查一次，所以这里不放
     * {@code HashMap}（装箱 + 可能的 resize），也不加锁。</p>
     */
    /**
     * 与 native 侧 {@code binder_registry.h} 的 {@code BOX_BINDER_MAX_INTERFACES} 同值。
     *
     * <p>{@code hook/proxies} 全量迁移后的实际登记数约 70 条，128 留一倍余量。两个数字
     * <b>必须同时改</b>：native 表先满会拒绝登记（日志 "native refused"），Java 表先满会
     * 打出 "interface table is full"，两种都表现为「某几个服务静默没有 hook」。</p>
     */
    private static final Interface[] INTERFACES = new Interface[128];
    private static volatile int interfaceCount = 0;

    private static volatile boolean installed = false;

    private NativeBinderRegistry() {
    }

    /**
     * 装 hook 并把已登记的表（重新）下发一遍。幂等。
     *
     * <p>顺序：先 native attach + 装 inline hook，再登记描述符 —— 登记项要携带 attach 阶段
     * 才造得出的 Java 令牌。</p>
     *
     * <p>失败只打日志：装不上时本进程只是「这一套 hook 不生效」，原有的
     * {@link BinderInvocationStub} 路径仍照常工作，绝不能因为这里失败而中断启动。</p>
     */
    public static synchronized void install() {
        if (installed) {
            return;
        }
        try {
            if (!VMCore.native_initBinderInterceptor()) {
                Log.w(TAG, "native binder interception unavailable; "
                        + "falling back to java-level binder stubs only");
                return;
            }
        } catch (Throwable t) {
            Log.w(TAG, "initBinderInterceptor failed", t);
            return;
        }
        installed = true;
        // 下发已经登记过的（正常情况下在 install() 之前不会有，但允许调用方先登记后安装）。
        for (int i = 0; i < interfaceCount; i++) {
            VMCore.native_registerBinderInterface(INTERFACES[i].descriptor);
        }
    }

    /** native 侧是否已成功装上拦截。 */
    public static boolean isInstalled() {
        return installed;
    }

    /**
     * 登记一个接口。必须在 {@link #install()} 之后调用（否则 native 侧没有令牌可携带）。
     *
     * @return 登记成功（含重复登记）返回 true
     */
    public static synchronized boolean register(Interface stub) {
        if (stub == null || stub.descriptor == null) {
            return false;
        }
        if (find(stub.descriptor) != null) {
            // 重复登记：保留先到的那一份，避免两套 hook 抢同一批事务。
            Log.w(TAG, "descriptor already registered: " + stub.descriptor);
            return true;
        }
        if (interfaceCount >= INTERFACES.length) {
            Log.e(TAG, "interface table is full (" + INTERFACES.length + "), ignoring "
                    + stub.descriptor);
            return false;
        }
        if (installed && !VMCore.native_registerBinderInterface(stub.descriptor)) {
            Log.w(TAG, "native refused to register " + stub.descriptor);
            return false;
        }
        INTERFACES[interfaceCount] = stub;
        // volatile 写放在最后：读侧看到 count 增大时，数组里那一条必然已完整写入。
        interfaceCount = interfaceCount + 1;
        Log.i(TAG, "registered " + stub.descriptor + " (" + stub.codeToName.size() + " methods)");
        return true;
    }

    /** 按描述符查找。未命中返回 null。可从任意线程调用。 */
    public static Interface find(String descriptor) {
        final int count = interfaceCount;
        for (int i = 0; i < count; i++) {
            final Interface candidate = INTERFACES[i];
            if (candidate != null && candidate.descriptor.equals(descriptor)) {
                return candidate;
            }
        }
        return null;
    }

    public static int count() {
        return interfaceCount;
    }

    /**
     * 一个被拦截的 AIDL 接口。
     *
     * <p>构造时反射 {@code $Stub} 上的 {@code TRANSACTION_*} 常量建立
     * {@code code → 方法名} 映射，与方法表一起冻结 —— binder 线程上不再碰反射查找。</p>
     */
    public static final class Interface {
        private final String descriptor;
        private final Class<?> interfaceClass;
        private final Map<Integer, String> codeToName;
        private final Map<String, Method> nameToMethod;
        private final Map<String, BinderMethodHook> nameToHook;
        /** 方法名 → 参数方向表；只对<b>确实有 out/inout 参数</b>的方法登记，其余走「全部 in」。 */
        private final Map<String, int[]> nameToDirections;

        /**
         * @param descriptor     AIDL 的 {@code DESCRIPTOR}（全限定接口名）
         * @param interfaceClass AIDL 接口类（不是 {@code $Stub}）
         * @param hooks          方法名 → hook；只有这里的名字才会被本地处理
         */
        public Interface(String descriptor, Class<?> interfaceClass,
                         Map<String, BinderMethodHook> hooks) {
            this(descriptor, interfaceClass, hooks, null);
        }

        /**
         * @param descriptor     AIDL 的 {@code DESCRIPTOR}（全限定接口名）
         * @param interfaceClass AIDL 接口类（不是 {@code $Stub}）
         * @param hooks          方法名 → hook；只有这里的名字才会被本地处理
         * @param outParams      方法名 → 每个参数的方向（{@link AidlParcelCodec#DIR_IN} /
         *                       {@link AidlParcelCodec#DIR_OUT} / {@link AidlParcelCodec#DIR_INOUT}）。
         *                       <b>只有带 out 参数的方法才需要登记</b>：AIDL 的 out 参数不在 data 里，
         *                       按「全部 in」解码会从错位处继续往下、末尾校验失败，整条 hook 静默
         *                       退化。带 out 参数的接口很少（Wallpaper / Location 的
         *                       {@code sendExtraCommand} / WindowSession 的 {@code relayout} 等），
         *                       方向抄自对应 {@code .aidl} 的声明。传 {@code null} 表示全是 in。
         */
        public Interface(String descriptor, Class<?> interfaceClass,
                         Map<String, BinderMethodHook> hooks,
                         Map<String, int[]> outParams) {
            if (descriptor == null || interfaceClass == null) {
                throw new IllegalArgumentException("descriptor / interfaceClass must not be null");
            }
            this.descriptor = descriptor;
            this.interfaceClass = interfaceClass;
            this.codeToName = Collections.unmodifiableMap(buildCodeToName(interfaceClass));
            this.nameToMethod = Collections.unmodifiableMap(buildNameToMethod(interfaceClass));
            this.nameToHook = hooks == null
                    ? Collections.<String, BinderMethodHook>emptyMap()
                    : Collections.unmodifiableMap(new HashMap<>(hooks));
            this.nameToDirections = outParams == null
                    ? Collections.<String, int[]>emptyMap()
                    : Collections.unmodifiableMap(new HashMap<>(outParams));
        }

        /**
         * 由 {@link NativeBinderInterceptor} 调用。返回 {@code HANDLED} 时 reply 已写好。
         *
         * <p>三段式，任何一段失败都退化为「原样转发」而不是硬着头皮写：</p>
         * <ol>
         *   <li>事务号 → 方法名 → (Method, hook)；任一缺失就不认领。</li>
         *   <li>解码参数。失败（编码变体对不上）就不认领 —— 少一个 hook 可以接受，
         *       把参数读错绝不可以。</li>
         *   <li>跑 hook。{@code beforeHook} 返回 null 且 hook 未声明
         *       {@code returnsNullResult()} 表示「不截断」，此时本层无能为力（没有目标
         *       binder 可以转发），一律退回 NOT_HANDLED。</li>
         * </ol>
         */
        int dispatch(int code, Parcel data, Parcel reply, int argsOffset) {
            final String name = codeToName.get(code);
            if (name == null) {
                return NativeBinderInterceptor.NOT_HANDLED;
            }
            final Method method = nameToMethod.get(name);
            final BinderMethodHook hook = nameToHook.get(name);
            if (method == null || hook == null || !hook.isEnable()) {
                return NativeBinderInterceptor.NOT_HANDLED;
            }

            // 写入点之前的解码必须无副作用：解码失败时 reply / data 都要保持原样。
            final int[] directions = nameToDirections.get(name);
            data.setDataPosition(argsOffset);
            final Object[] args = AidlParcelCodec.decodeArgs(data, method, directions);
            if (args == null) {
                // decodeArgs 失败时已把指针还原。native 侧还会再还原一次，双保险。
                return NativeBinderInterceptor.NOT_HANDLED;
            }

            final Object result;
            try {
                result = hook.beforeHook(args);
            } catch (Throwable t) {
                // 到这里还没写过 reply，可以把异常按 AIDL 约定写进去并就地结束。
                Log.w(TAG, "hook " + name + " threw, replying with exception", t);
                return writeException(reply, t);
            }
            if (result == null && !hook.returnsNullResult()) {
                // 不截断：本层没有目标 binder，交还给 native 原样转发。
                return NativeBinderInterceptor.NOT_HANDLED;
            }

            if (reply == null) {
                // oneway 事务没有 reply。截断型 hook 在本地丢弃即可。
                return NativeBinderInterceptor.HANDLED;
            }
            try {
                reply.writeNoException();
                AidlParcelCodec.writeResult(reply, method, result, directions, args);
            } catch (Throwable t) {
                // 不能退回转发：hook 可能已经执行过有副作用的真实调用（ask-real），再转发
                // 原始事务就是重复执行一次（addToDisplay 重复加窗、写接口重复生效）。这里把
                // 已写的半截 reply 清掉，按 AIDL 约定写异常结束这条事务 —— 客户端拿到的是
                // 明确的异常而不是「参数读坏后的 null / 崩溃」。
                Log.w(TAG, "unable to write the reply of " + name, t);
                if (reply == null) {
                    return NativeBinderInterceptor.HANDLED;
                }
                try {
                    reply.setDataSize(0);
                    reply.setDataPosition(0);
                } catch (Throwable ignored) {
                    // 清不掉就按已写内容返回：至少不要再重复执行。
                }
                return writeException(reply, t);
            }
            return NativeBinderInterceptor.HANDLED;
        }

        private static int writeException(Parcel reply, Throwable t) {
            if (reply == null) {
                // oneway：异常无处可写，只能吞掉。与真实 oneway 调用的语义一致。
                return NativeBinderInterceptor.HANDLED;
            }
            try {
                reply.writeException(t instanceof Exception ? (Exception) t
                        : new RuntimeException(t));
                return NativeBinderInterceptor.HANDLED;
            } catch (Throwable ignored) {
                // 走到这里说明 beforeHook 已经跑过了（可能已代问真实服务、有副作用）。
                // 退回 NOT_HANDLED 会让 native 把原始事务再转发一次 —— 那就是重复执行，
                // 比 reply 里少一个异常严重得多。这里就地结束这条事务。
                return NativeBinderInterceptor.HANDLED;
            }
        }

        /**
         * {@code code → AIDL 方法名}。
         *
         * <p>AIDL 生成代码里事务号就是 {@code FIRST_CALL_TRANSACTION} + 方法声明顺序，同时
         * 会生成 {@code TRANSACTION_<方法名大写>} 常量。常量可能落在接口上，也可能落在
         * {@code $Stub} 上（不同 ROM / 不同 AIDL 版本），两个类都扫。</p>
         */
        private static Map<Integer, String> buildCodeToName(Class<?> interfaceClass) {
            final Map<Integer, String> map = new HashMap<>();
            Class<?> stubClass = null;
            try {
                stubClass = Class.forName(interfaceClass.getName() + "$Stub",
                        false, interfaceClass.getClassLoader());
            } catch (Throwable ignored) {
                // 没有 $Stub：只能是接口上那份常量，继续。
            }
            final Class<?>[] owners = {stubClass, interfaceClass};
            for (Class<?> owner : owners) {
                if (owner == null) {
                    continue;
                }
                for (Field field : owner.getDeclaredFields()) {
                    final String fieldName = field.getName();
                    if (!fieldName.startsWith("TRANSACTION_") || field.getType() != int.class) {
                        continue;
                    }
                    try {
                        field.setAccessible(true);
                        final int code = field.getInt(null);
                        final String name = lowerFirst(
                                fieldName.substring("TRANSACTION_".length()));
                        // 接口上的常量是 AIDL 生成的原件，同名冲突时以它为准。
                        if (!map.containsKey(code) || owner == interfaceClass) {
                            map.put(code, name);
                        }
                    } catch (Throwable ignored) {
                        // R8 改名 / 非常量：跳过这一条，其余仍可用。
                    }
                }
            }
            if (map.isEmpty()) {
                Log.w(TAG, "no TRANSACTION_* constants on " + interfaceClass.getName()
                        + "; this interface cannot be intercepted");
            }
            return map;
        }

        private static Map<String, Method> buildNameToMethod(Class<?> interfaceClass) {
            final Map<String, Method> map = new HashMap<>();
            for (Method method : interfaceClass.getMethods()) {
                final String name = method.getName();
                final Method existing = map.get(name);
                // 同名重载：留参数最少的那个。AIDL 里重载极少，选一个可调用签名当解码模板
                // 是最稳的降级。
                if (existing == null || method.getParameterCount() < existing.getParameterCount()) {
                    try {
                        method.setAccessible(true);
                        map.put(name, method);
                    } catch (Throwable ignored) {
                        // 不可访问：跳过
                    }
                }
            }
            return map;
        }

        private static String lowerFirst(String name) {
            if (name == null || name.isEmpty()) {
                return name;
            }
            return Character.toLowerCase(name.charAt(0)) + name.substring(1);
        }

        public String getDescriptor() {
            return descriptor;
        }

        public Class<?> getInterfaceClass() {
            return interfaceClass;
        }
    }
}
