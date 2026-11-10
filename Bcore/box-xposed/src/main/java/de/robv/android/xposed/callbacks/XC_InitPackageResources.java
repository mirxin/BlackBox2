package de.robv.android.xposed.callbacks;

/**
 * {@code IXposedHookInitPackageResources} 的入口参数。
 *
 * <p>为编译兼容而存在：本框架不支持资源替换，这个参数不会被实例化。</p>
 */
public class XC_InitPackageResources {

    public static final class InitPackageResourcesParam {
        public String packageName;
        /** 恒为 null：资源 hook 未实现。 */
        public Object res;
    }
}
