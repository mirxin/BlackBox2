package de.robv.android.xposed.callbacks;

/**
 * 所有回调的公共基类，对应 Xposed API 82 的 {@code de.robv.android.xposed.callbacks.XCallback}。
 *
 * <p>存在的意义是<b>二进制兼容</b>：api82 的 {@code XC_MethodHook} / {@code XC_LoadPackage.LoadPackageParam}
 * 等类型都继承它，模块代码里会出现</p>
 * <pre>
 *   new XC_MethodHook(XCallback.PRIORITY_HIGHEST) { ... }
 *   param.getExtra()
 * </pre>
 * <p>这类引用在链接期要求 {@code XCallback} 与 {@code XCallback$Param} 真实存在，否则模块
 * 一加载就 {@code NoSuchClassDefFoundError}。这里按 api82 的签名复刻，行为保持一致。</p>
 */
public abstract class XCallback {

    /** 数值越大越先执行。与 api82 的常量值一致。 */
    public static final int PRIORITY_DEFAULT = 50;
    public static final int PRIORITY_LOWEST = -10000;
    public static final int PRIORITY_LOW = -1000;
    public static final int PRIORITY_HIGH = 1000;
    public static final int PRIORITY_HIGHEST = 10000;

    /** 回调优先级。api82 里是 public final 字段，模块可能直接读它。 */
    public final int priority;

    public XCallback() {
        this.priority = PRIORITY_DEFAULT;
    }

    public XCallback(int priority) {
        this.priority = priority;
    }

    /**
     * 回调参数的基类。api82 里通过它携带一个 {@code Bundle extra}。
     *
     * <p>本框架没有 zygote 阶段，{@code extra} 永远是 null；保留这个类型与
     * {@link #getExtra()} 只是为了二进制兼容（模块里 {@code param.getExtra()} 不会
     * {@code NoSuchMethodError}）。</p>
     *
     * @param <T> 实际参数类型
     */
    public static abstract class Param<T> {
        /** api82 的类型是 Bundle；本框架不提供，恒为 null。 */
        private Object extra;

        @SuppressWarnings("unchecked")
        public T getExtra() {
            return (T) extra;
        }

        protected void setExtra(Object extra) {
            this.extra = extra;
        }
    }
}
