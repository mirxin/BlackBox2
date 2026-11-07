package xin.micro.blackbox.client.plugins;

public final class PluginDescriptor {
    public final int apiVersion;
    public final String id;
    public final String name;
    public final String description;
    public final int versionCode;
    public final String dex;
    public final String mainClass;
    /**
     * 插件是否启用。
     *
     * <p>禁用不修改 zip 内容，只把文件名从 {@code <id>.zip} 改成 {@code <id>.zip.disable}
     * （见 {@code PluginManager#DISABLED_SUFFIX}），所以启用状态只能由文件名推导，
     * 无法从 {@code boxplugin.json} 里读到。</p>
     */
    public final boolean enabled;

    PluginDescriptor(int apiVersion, String id, String name, String description,
            int versionCode, String dex, String mainClass, boolean enabled) {
        this.apiVersion = apiVersion;
        this.id = id;
        this.name = name;
        this.description = description;
        this.versionCode = versionCode;
        this.dex = dex;
        this.mainClass = mainClass;
        this.enabled = enabled;
    }
}