package xin.micro.blackbox.client.hook.base;

import xin.micro.blackbox.client.hook.BinderMethodHook;

/**
 * Binder 级（{@link BinderMethodHook} 体系）的固定返回值 Hook。
 *
 * <p>与 {@link ResultStaticMethodHook} 作用相同，但服务于 {@code BinderInvocationStubX}
 * 那一套「transact → 方法名 → hook」的链路：参数是已从 Parcel 解出来的 {@code Object[]}。</p>
 *
 * <p>两个容易踩的点：</p>
 *
 * <ul>
 *   <li>返回值类型必须与 AIDL 声明一致。boolean 接口给 {@code null} 会在访客侧自动拆箱
 *       NPE；集合接口给 {@code null} 会让客户端 {@code slice.getList()} NPE。这里用
 *       {@link #returnsNullResult()} 显式区分「不拦截」与「拦截并返回 null」。</li>
 *   <li>{@code getInstalledPackages} / {@code queryIntentActivities} 这类集合接口的声明类型
 *       是 {@code ParceledListSlice}，必须用 {@code ParceledListSliceCompat.create(...)}
 *       包一层，直接给 {@code List} 会被 {@code AidlParcelCodec} 当成「声明 Parcelable」而
 *       写错编码。</li>
 * </ul>
 */
public class ResultBinderHook extends BinderMethodHook {

    private final Object mResult;
    private final boolean mInterceptNull;

    public ResultBinderHook(Object result) {
        this(result, false);
    }

    /**
     * @param result        要返回的值（可以是 null）
     * @param interceptNull true 表示连 null 也作为最终结果（等价于覆写
     *                      {@link #returnsNullResult()}）
     */
    public ResultBinderHook(Object result, boolean interceptNull) {
        this.mResult = result;
        this.mInterceptNull = interceptNull;
    }

    @Override
    protected Object beforeHook(Object[] args) {
        return mResult;
    }

    @Override
    protected boolean returnsNullResult() {
        return mInterceptNull;
    }

    /** 供需要在 {@code afterHook} 里改写的子类读取。 */
    protected Object getResult() {
        return mResult;
    }
}
