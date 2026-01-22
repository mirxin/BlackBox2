package top.niunaijun.blackbox.plugin;

import java.util.Map;
import java.util.HashMap;
import java.util.Objects;

public class PluginManager {
    //实现一个插件管理器
    private static PluginManager instance;
    private Map<String, Plugin> plugins;

    private PluginManager() {
        plugins = new HashMap<>();
    }

    public static synchronized PluginManager getInstance() {
        if (instance == null) {
            instance = new PluginManager();
        }
        return instance;
    }

    public void addPlugin(String name, Plugin plugin) {
        Objects.requireNonNull(name, "name");
        Objects.requireNonNull(plugin, "plugin");
        plugins.put(name, plugin);
    }

    public Plugin getPlugin(String name) {
        return plugins.get(name);
    }

    public boolean hasPlugin(String name) {
        return plugins.containsKey(name);
    }
    
    public void initializePlugins() {
        for (Plugin plugin : plugins.values()) {
            plugin.load();
        }
    }
}
