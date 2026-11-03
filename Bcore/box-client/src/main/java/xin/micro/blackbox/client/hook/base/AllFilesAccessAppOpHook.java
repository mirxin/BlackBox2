package xin.micro.blackbox.client.hook.base;

import android.app.AppOpsManager;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.AllFilesAccess;

/**
 * appops 侧的「所有文件访问」放行。
 *
 * <p>命中 {@code OP_MANAGE_EXTERNAL_STORAGE} 时直接给出「已允许」，其它 op 一律保持原有行为
 * （把 uid/包名改写成宿主，让系统按宿主身份判定）。</p>
 *
 * <p>返回值按入口分四种：</p>
 * <ul>
 *   <li>{@link #KIND_CHECK}：{@code checkOperation*}，返回 int {@code MODE_ALLOWED}；</li>
 *   <li>{@link #KIND_NOTE}：{@code noteOperation*}/{@code startOperation*}。这一类在不同版本上
 *       返回类型不同 —— 早期版本返回 int，较新版本返回 {@code SyncNotedAppOp}
 *       （框架会立刻读它的 {@code getOpMode()}）。所以不能写死返回某一种，
 *       必须按被 hook 方法的声明返回类型分派，否则会在其中一端抛
 *       {@code ClassCastException} 把访客的调用打断；</li>
 *   <li>{@link #KIND_FINISH}：{@code finishOperation*}，返回 void。我们从来没有真正
 *       start 过这个 op，所以也不能把 finish 透传给 system_server；</li>
 *   <li>{@link #KIND_NOTE_ALWAYS}：{@code noteProxyOperation*}，对所有 op 都回答「已允许」
 *       （沿用本工程原有的「代理 op 一律放行」策略），同样按声明返回类型给出 int 或
 *       {@code SyncNotedAppOp}。</li>
 * </ul>
 */
public class AllFilesAccessAppOpHook extends StaticMethodHook {

    public static final int KIND_CHECK = 0;
    public static final int KIND_NOTE = 1;
    public static final int KIND_FINISH = 2;
    public static final int KIND_NOTE_ALWAYS = 3;

    private final int mOpIndex;
    private final int mPkgIndex;
    private final int mKind;

    /**
     * @param name     方法名
     * @param opIndex  op 参数下标（check/note 族是 0，start/finish 族是 1）
     * @param pkgIndex 包名参数下标；未命中本 op 时按它与 {@code pkgIndex - 1} 一起改写成宿主身份
     * @param kind     {@link #KIND_CHECK} / {@link #KIND_NOTE} / {@link #KIND_FINISH} /
     *                 {@link #KIND_NOTE_ALWAYS}
     */
    public AllFilesAccessAppOpHook(String name, int opIndex, int pkgIndex, int kind) {
        super(name);
        this.mOpIndex = opIndex;
        this.mPkgIndex = pkgIndex;
        this.mKind = kind;
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        if (mKind == KIND_NOTE_ALWAYS) {
            // 代理 op 一律放行（沿用本工程既有策略），但 op 号仍要用真实的那一个：
            // SyncNotedAppOp#getOp() 会出现在 OnOpNotedCallback 里，填错 op 会把
            // 无关的 note 报成「所有文件访问」。
            Object noted = buildAllowedNote(method, args, -1, -1, opCode(args));
            return noted != null ? noted : super.hook(who, method, args);
        }
        if (AllFilesAccess.isManageExternalStorageOp(args, mOpIndex)) {
            switch (mKind) {
                case KIND_CHECK:
                    // checkOperation 系列在所有版本上都返回 int。
                    return AppOpsManager.MODE_ALLOWED;
                case KIND_NOTE: {
                    Object noted = buildAllowedNote(method, args, mPkgIndex, mPkgIndex + 1,
                            AllFilesAccess.OP_MANAGE_EXTERNAL_STORAGE);
                    if (noted != null) {
                        return noted;
                    }
                    break;
                }
                case KIND_FINISH:
                    if (method.getReturnType() == void.class) {
                        return null;
                    }
                    break;
                default:
                    break;
            }
        }
        // 其它 op（或本 op 无法伪造返回值）：沿用原逻辑，把 (uid, package) 换成宿主身份。
        ReplaceUidAndPackageMethodHook.replaceUidAndPackage(args, mPkgIndex);
        return super.hook(who, method, args);
    }

    /**
     * 按被 hook 方法的声明返回类型，造一个「已允许」的 note 结果。
     *
     * <p>{@code noteOperation}/{@code startOperation} 的返回类型在版本间变过
     * （int → {@code SyncNotedAppOp}）；同时返回 int 与 SyncNotedAppOp 都不行，
     * 直接返回其中一种会在另一端被框架强转失败。所以这里只看
     * {@code method.getReturnType()}。</p>
     *
     * @param pkgIndex  包名参数下标，传负数表示「不猜包名」（{@code noteProxyOperation*} 的
     *                  参数里只有一个 message 字符串，猜错会把堆栈当成包名写进结果）
     * @param attrIndex {@code attributionTag} 参数下标，传负数表示不知道
     * @param opCode    要写进 {@code SyncNotedAppOp} 的 op 号；传负数表示不知道
     * @return int 版本、{@code SyncNotedAppOp} 版本，或 void 方法的 null；
     *         确实伪造不出来时返回 null，由调用方回退真实实现
     */
    private static Object buildAllowedNote(Method method, Object[] args, int pkgIndex,
            int attrIndex, int opCode) {
        Class<?> returnType = method.getReturnType();
        if (returnType == void.class) {
            return null;
        }
        if (returnType == int.class || returnType == Integer.class) {
            return AppOpsManager.MODE_ALLOWED;
        }
        if (returnType == boolean.class || returnType == Boolean.class) {
            return Boolean.TRUE;
        }
        String pkg = null;
        if (pkgIndex >= 0) {
            pkg = stringArg(args, pkgIndex);
            if (pkg == null) {
                pkg = firstString(args);
            }
        }
        String attributionTag = stringArg(args, attrIndex);
        int op = opCode >= 0 ? opCode : AllFilesAccess.OP_MANAGE_EXTERNAL_STORAGE;
        return AllFilesAccess.newAllowedSyncNotedAppOp(op, attributionTag, pkg);
    }

    /** 取 {@link #mOpIndex} 指向的 op 号；取不到时返回 -1。 */
    private int opCode(Object[] args) {
        if (args == null || mOpIndex < 0 || mOpIndex >= args.length) {
            return -1;
        }
        Object value = args[mOpIndex];
        return value instanceof Integer ? (Integer) value : -1;
    }

    private static String firstString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof String) {
                return (String) arg;
            }
        }
        return null;
    }

    private static String stringArg(Object[] args, int index) {
        if (args == null || index < 0 || index >= args.length) {
            return null;
        }
        Object value = args[index];
        return value instanceof String ? (String) value : null;
    }
}
