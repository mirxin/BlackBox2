package de.robv.android.xposed;

import de.robv.android.xposed.callbacks.XC_InitPackageResources;

/**
 * 模块入口之一：资源替换。
 *
 * <p><b>本框架暂不支持资源替换</b>：访客的资源是与宿主 AssetManager 隔离的，
 * 没有 zygote 阶段的 Resources 注入点。实现这个接口的模块可以正常加载、其它入口
 * （{@link IXposedHookLoadPackage}）照常工作，但 {@code handleInitPackageResources}
 * <b>不会被调用</b>，加载时会打一条警告日志。</p>
 */
public interface IXposedHookInitPackageResources {
    void handleInitPackageResources(XC_InitPackageResources.InitPackageResourcesParam resparam)
            throws Throwable;
}
