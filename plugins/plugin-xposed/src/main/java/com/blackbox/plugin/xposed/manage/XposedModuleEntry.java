package com.blackbox.plugin.xposed.manage;

import java.io.File;

/**
 * 管理界面列表里的一行：模块 id、APK 文件、启用状态、作用域与诊断信息。
 *
 * <p>数据来源是 {@code config.json} 的 {@code modules[]}，<b>不是</b>目录里扫到的
 * APK：目录里可能有已经删掉的条目留下的孤儿 APK、也可能有用户手工放进来还没写进
 * 配置的文件。两种情况都在 {@link #getState()} / {@link #getDetail()} 里体现出来。</p>
 */
public final class XposedModuleEntry {

    /** APK 文件与配置是否对得上。 */
    public enum State {
        /** 配置里有、APK 存在、能读出入口。 */
        OK,
        /** 配置里有，但 APK 文件不存在（被手工删了 / 复制失败）。 */
        APK_MISSING,
        /** 配置里有，APK 也在，但读不出 {@code assets/xposed_init}（不是合法 Xposed 模块）。 */
        INVALID
    }

    private final String id;
    private final String apkName;
    private final File apkFile;
    private final boolean enabled;
    private final String scopeText;
    private final State state;
    private final String detail;
    private final String apiVersionText;
    private final String diagnostic;

    public XposedModuleEntry(String id, String apkName, File apkFile, boolean enabled,
                             String scopeText, State state, String detail) {
        this(id, apkName, apkFile, enabled, scopeText, state, detail, null, null);
    }

    public XposedModuleEntry(String id, String apkName, File apkFile, boolean enabled,
                             String scopeText, State state, String detail,
                             String apiVersionText, String diagnostic) {
        this.id = id;
        this.apkName = apkName;
        this.apkFile = apkFile;
        this.enabled = enabled;
        this.scopeText = scopeText;
        this.state = state;
        this.detail = detail;
        this.apiVersionText = apiVersionText;
        this.diagnostic = diagnostic;
    }

    public String getId() {
        return id;
    }

    public String getApkName() {
        return apkName;
    }

    public File getApkFile() {
        return apkFile;
    }

    public boolean isEnabled() {
        return enabled;
    }

    /** 作用域的可读描述，例如「全部应用」或「2 个包 / 全部进程」。 */
    public String getScopeText() {
        return scopeText;
    }

    public State getState() {
        return state;
    }

    /** 状态细节：无效模块的失败原因、缺失 APK 的期望路径。 */
    public String getDetail() {
        return detail;
    }

    /**
     * 模块接口版本的可读描述，例如 {@code API 82}。
     *
     * <p>Xposed 模块 APK 的 {@code AndroidManifest} 里有
     * {@code <meta-data android:name="xposedminversion" android:value="82"/>}，
     * 表示它针对哪个 Xposed API 编译。这一栏是排查「模块加载不了」的第一手信息：
     * 声明 {@code 93} / {@code 89} 的模块用到了 api82 没有的入口，本框架跑不起来。
     * 读不到时显示 {@code 未声明}。</p>
     */
    public String getApiVersionText() {
        return apiVersionText;
    }

    /**
     * 给排查用的一行诊断摘要：入口数量、native 库、dex。
     * 例如 {@code 1 个入口 / 无 native / classes.dex 正常}。
     */
    public String getDiagnostic() {
        return diagnostic;
    }

    public boolean isBroken() {
        return state != State.OK;
    }

    @Override
    public String toString() {
        return "XposedModuleEntry{id=" + id + ", apk=" + apkName
                + ", enabled=" + enabled + ", state=" + state
                + ", api=" + apiVersionText + '}';
    }
}
