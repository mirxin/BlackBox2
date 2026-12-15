package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.IInterface;

/**
 * Created by Milk on 4/8/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>内容提供者身份改写的静态入口。</p>
 *
 * <p>旧实现是 {@code ClassInvocationStub}：用 {@code java.lang.reflect.Proxy} 包一层真实
 * provider，在 {@code invoke} 里改 {@code AttributionSource}/{@code callingPkg} 再转发。
 * 迁移后（契约 §7.2）改成<b>纯工具类 + 真实 Binder 外壳</b>：
 * {@link #wrap(IInterface, String)} 把真实 provider 交给 {@link ProviderCallBridge}，由它在
 * {@code onTransact} 里改写身份首参并转发。整条链路没有动态代理对象。</p>
 *
 * <p>签名 {@code wrap(IInterface, String): IInterface} 是批次 E
 * （{@code ActivityManagerStub.getContentProvider} 的 {@code ContentProviderWrapper}）
 * 按此<b>逐字反射</b>调用的，不能改。</p>
 */
public final class ContentProviderStub {

    public static final String TAG = "ContentProviderStub";

    private ContentProviderStub() {
    }

    /**
     * 把真实 provider 包成「调用身份换成宿主」的代理。
     *
     * @param provider        真实 provider（{@code ContentProviderHolder.provider} /
     *                        {@code ProviderClientRecord.mProvider} /
     *                        {@code ContentProviderClient.mContentProvider}）
     * @param hostPackageName 宿主包名；null 时只改 uid 不改包名
     * @return 可直接赋给 {@code IContentProvider} 字段的对象；provider 为 null 时返回 null；
     *         包装失败时返回原 provider（保证功能不退化）
     */
    public static IInterface wrap(IInterface provider, String hostPackageName) {
        return ProviderCallBridge.wrap(provider, hostPackageName, false);
    }

    /**
     * 该 provider 是否已被本工具类包装过。
     *
     * <p>{@code ContentProviderDelegate} 原先用 {@code iInterface instanceof Proxy} 去重；
     * 现在是真实 Binder 外壳，判定改成看 {@code asBinder()} 是不是
     * {@link ProviderCallBridge}。重复包装虽已被 {@link ProviderCallBridge#wrap} 自身挡住，
     * 但调用方显式判断可以避免无意义调用。</p>
     */
    public static boolean isWrapped(IInterface provider) {
        return ProviderCallBridge.isWrapped(provider);
    }
}
