package xin.micro.blackbox.client.hook;

/** native binder 拦截的唯一 hook 基类；无 afterHook（before 返回 null 且 returnsNullResult()==false 表示不拦截）。 */
public abstract class BinderMethodHook {
    // 非 null 即截断并作为返回值；null 默认交 native 原样转发。
    protected Object beforeHook(Object[] args) {
        return null;
    }

    // true 让 beforeHook 的 null 也表示「已截断」（void 截断型必须 true）。
    protected boolean returnsNullResult() {
        return false;
    }

    // false 时 dispatch 直接不认领该事务。
    protected boolean isEnable() {
        return true;
    }
}
