package xin.micro.blackbox.client.hook.proxies.pm;

/**
 * 旧版 {@code IPackageManager} 代理 —— <b>已停用</b>，仅保留类名以防外部（插件 / Xposed 模块）
 * 按名字引用它。
 *
 * <h3>为什么删掉实现</h3>
 *
 * <p>本类原来是 {@code BinderInvocationStub}（走 {@code java.lang.reflect.Proxy}）版本，
 * 与 {@link LitePackageManagerStub} 功能重叠，且有两个致命问题：</p>
 *
 * <ol>
 *   <li><b>会被 native 调到</b>：{@code inject()} 把 reflect.Proxy 写进
 *       {@code ActivityThread.sPackageManager} 与 {@code ApplicationPackageManager#mPM}。
 *       {@code ApplicationPackageManager} 会被 JNI（{@code CallObjectMethod}）直接调用，
 *       而 reflect.Proxy 生成类的 ArtMethod 用的是 {@code java.lang.reflect.Proxy} 自己的
 *       dex cache，CheckJNI 取 shorty 时索引到无关方法 → 直接
 *       {@code Runtime aborting}（知识库 §3.3）。</li>
 *   <li><b>两套 hook 会互相覆盖</b>：两者都往 {@code ActivityThread.sPackageManager} 写，
 *       同时启用时后注入的那个赢，前一个的 hook 表全部失效，且会在每次
 *       {@code getPackageInfo} 上多套一层代理（binder 往返翻倍）。</li>
 * </ol>
 *
 * <p>真正的实现见 {@link LitePackageManagerStub}：对外只暴露 dex 定义的真实
 * {@code IPackageManager$Stub$Proxy}，hook 放在 {@code BinderProxy} 的 {@code transact} 上，
 * 并用 {@code AidlParcelCodec} 按 AIDL 声明类型编解码。</p>
 *
 * <p>本类<b>不再</b>实现 {@code IInjectHook}，所以即使有人误把它注册进
 * {@code HookManager} 也编译不过，不会再出现「两套 PM 代理互相覆盖」。</p>
 */
@Deprecated
public final class PackageManagerStub {

    private PackageManagerStub() {
    }

    /**
     * @deprecated 用 {@link LitePackageManagerStub}。
     */
    @Deprecated
    public static String liveImplementation() {
        return LitePackageManagerStub.class.getName();
    }
}
