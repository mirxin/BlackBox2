package xin.micro.blackbox.client.hook;

/** 固定返回 result 的 hook；interceptNull 即 returnsNullResult()。 */
public final class ConstantHook extends BinderMethodHook {
    private final Object result;
    private final boolean interceptNull;

    public ConstantHook(Object result) {
        this(result, false);
    }

    public ConstantHook(Object result, boolean interceptNull) {
        this.result = result;
        this.interceptNull = interceptNull;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        return result;
    }

    @Override
    protected boolean returnsNullResult() {
        return interceptNull;
    }
}
