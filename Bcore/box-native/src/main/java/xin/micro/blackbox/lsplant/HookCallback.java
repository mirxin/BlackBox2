package xin.micro.blackbox.lsplant;

public interface HookCallback {
    /**
     * 被 hook 方法的回调。
     *
     * 注意：本框架是「直接替换」语义，原方法不会自动执行。
     * 若要执行原方法，必须调用 handle.invokeOriginal(receiver, args)，
     * 并把它的返回值作为本方法的返回值返回。
     *
     * @param handle 当前 hook 的句柄，可调用 invokeOriginal 执行原方法
     * @param receiver 原方法的 this 对象（静态方法为 null）
     * @param args 原方法的参数
     * @return 被 hook 方法的最终返回值。若原方法返回 void，返回 null 即可。
     */
    Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable;
}