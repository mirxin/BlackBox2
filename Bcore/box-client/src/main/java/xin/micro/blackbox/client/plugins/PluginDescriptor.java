package xin.micro.blackbox.client.plugins;

public final class PluginDescriptor {
    public final int apiVersion;
    public final String id;
    public final String name;
    public final String description;
    public final int versionCode;
    public final String dex;
    public final String mainClass;

    PluginDescriptor(int apiVersion, String id, String name, String description,
            int versionCode, String dex, String mainClass) {
        this.apiVersion = apiVersion;
        this.id = id;
        this.name = name;
        this.description = description;
        this.versionCode = versionCode;
        this.dex = dex;
        this.mainClass = mainClass;
    }
}