package top.niunaijun.blackbox.plugin;

public abstract class Plugin {
    public String name;

    public void load() {
        // 插件加载逻辑
    }
    public void unload() {
        // 插件卸载逻辑
    }
}