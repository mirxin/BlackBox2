package xin.micro.blackbox.client.plugins;

import java.io.File;

public interface BlackBoxPlugin {
    boolean onLoad(File pluginDir);

    default void onEvent(PluginEvent event, Object... args) {
    }
}