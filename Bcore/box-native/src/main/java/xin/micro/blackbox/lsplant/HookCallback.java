package xin.micro.blackbox.lsplant;

public interface HookCallback {
    /**
     * 被 hook 方法（或构造方法）的回调。
     *
     * <p>注意：本框架是「直接替换」语义，原方法不会自动执行。
     * 若要执行原方法，必须调用 {@code handle.invokeOriginal(receiver, args)}，
     * 并把它的返回值作为本方法的返回值返回。</p>
     *
     * <p>构造方法：{@code receiver} 是正在构造的对象（{@code args[0]}），
     * {@code args} 是构造方法参数。不调用 {@code invokeOriginal} 就不会执行原构造方法体，
     * 对象会停在字段未初始化的状态；{@code <init>} 的返回类型是 void，
     * 所以本方法的返回值会被丢弃，返回 null 即可。</p>
     *
     * @param handle 当前 hook 的句柄，可调用 invokeOriginal 执行原方法
     * @param receiver 原方法的 this 对象（静态方法为 null；构造方法为正在构造的对象）
     * @param args 原方法的参数（不含 this）
     * @return 被 hook 方法的最终返回值。若原方法 / 构造方法返回 void，返回 null 即可。
     */
    Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable;
}
