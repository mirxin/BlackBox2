package xin.micro.blackbox.client.plugins;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.util.Log;

import dalvik.system.DexClassLoader;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.utils.FileUtils;

public final class PluginManager {
    public static final int API_VERSION = 1;
    private static final String TAG = "BlackBoxPlugin";
    private static final String CONFIG_FILE = "boxplugin.json";
    private static final String ARCHIVE_SUFFIX = ".zip";
    /**
     * 禁用插件的做法：不改 zip 内容，只把文件名从 {@code <id>.zip} 改成
     * {@code <id>.zip.disable}（即“插件名字末尾追加 .disable”）。
     *
     * <p>启用状态完全由文件名推导，不额外存状态：{@code loadPlugins} 只扫
     * {@code .zip}，被禁用的不会进虚拟进程；{@code syncInstalledPlugins} 不会把
     * 被禁用插件的归档同步进 cache 目录，并顺手清掉它残留的缓存副本与解压目录。</p>
     */
    public static final String DISABLED_SUFFIX = ".disable";
    private static final long MAX_ARCHIVE_SIZE = 128L * 1024L * 1024L;
    private static final long MAX_EXTRACTED_SIZE = 256L * 1024L * 1024L;
    private static final List<LoadedPlugin> LOADED_PLUGINS = new ArrayList<>();

    private PluginManager() {
    }

    public static File getPluginFilesDir(Context context) {
        return new File(context.getFilesDir(), "plugins");
    }

    public static synchronized List<PluginDescriptor> getInstalledPlugins(Context context) {
        File pluginFilesDir = getPluginFilesDir(context);
        File[] archives = pluginFilesDir.listFiles(
                (dir, name) -> name.endsWith(ARCHIVE_SUFFIX) || name.endsWith(ARCHIVE_SUFFIX + DISABLED_SUFFIX));
        if (archives == null || archives.length == 0) {
            return Collections.emptyList();
        }
        List<PluginDescriptor> descriptors = new ArrayList<>();
        // 极端情况（手工拷贝）下 <id>.zip 与 <id>.zip.disable 可能同时存在，
        // 同一个 id 只保留启用状态为真的那份
        Map<String, PluginDescriptor> byId = new LinkedHashMap<>();
        for (File archive : archives) {
            String id = resolveId(archive.getName());
            if (id == null) {
                continue;
            }
            try {
                PluginDescriptor descriptor = readDescriptor(archive, id, isEnabledArchive(archive.getName()));
                PluginDescriptor existing = byId.get(id);
                if (existing == null || (!existing.enabled && descriptor.enabled)) {
                    byId.put(id, descriptor);
                }
            } catch (Exception e) {
                Log.w(TAG, "Ignoring invalid plugin archive " + archive.getName(), e);
            }
        }
        descriptors.addAll(byId.values());
        Collections.sort(descriptors, Comparator.comparing(plugin -> plugin.id));
        return descriptors;
    }

    /**
     * 启用 / 禁用插件。只改文件名（{@code <id>.zip} &lt;-&gt; {@code <id>.zip.disable}），
     * 不动 zip 内容；禁用后 {@code syncInstalledPlugins} 会把对应缓存与已解压目录清掉，
     * 于是下次启动 {@code loadPlugins} 不会再加载它。
     *
     * @return 操作后的启用状态
     */
    public static synchronized boolean setPluginEnabled(Context context, String id, boolean enabled)
            throws IOException {
        if (!isValidId(id)) {
            throw new IOException("无效的插件 ID");
        }
        File pluginFilesDir = getPluginFilesDir(context);
        File enabledArchive = new File(pluginFilesDir, id + ARCHIVE_SUFFIX);
        File disabledArchive = new File(pluginFilesDir, id + ARCHIVE_SUFFIX + DISABLED_SUFFIX);
        if (enabled) {
            if (enabledArchive.isFile()) {
                return true;
            }
            if (!disabledArchive.isFile()) {
                throw new IOException("插件不存在：" + id);
            }
            if (!disabledArchive.renameTo(enabledArchive)) {
                throw new IOException("无法启用插件：" + id);
            }
            // 启用后重新推到应用缓存目录，下次启动即可加载
            syncInstalledPlugins(context);
            return true;
        }
        if (disabledArchive.isFile()) {
            return false;
        }
        if (!enabledArchive.isFile()) {
            throw new IOException("插件不存在：" + id);
        }
        if (!enabledArchive.renameTo(disabledArchive)) {
            throw new IOException("无法禁用插件：" + id);
        }
        // 清掉应用缓存里的副本与已解压目录，避免正在运行的虚拟进程以为它还启用着
        deleteCachedArchives(id);
        deleteRecursively(new File(BEnvironmentX.PrivateRoot.Cache.getDir(), id));
        return false;
    }

    public static synchronized PluginDescriptor importPlugin(Context context, Uri uri) throws IOException {
        String fileName = getDisplayName(context.getContentResolver(), uri);
        if (fileName == null || !fileName.toLowerCase(java.util.Locale.ROOT).endsWith(ARCHIVE_SUFFIX)) {
            throw new IOException("插件文件必须使用 .zip 后缀");
        }
        String expectedId = fileName.substring(0, fileName.length() - ARCHIVE_SUFFIX.length());
        if (!isValidId(expectedId)) {
            throw new IOException("插件文件名必须是英文 ID，例如 kirito.zip");
        }

        File pluginFilesDir = getPluginFilesDir(context);
        if (!pluginFilesDir.isDirectory() && !pluginFilesDir.mkdirs()) {
            throw new IOException("无法创建插件目录");
        }
        File temporaryFile = new File(pluginFilesDir, expectedId + ARCHIVE_SUFFIX + ".importing");
        File destination = new File(pluginFilesDir, joinedName(expectedId, true));
        try {
            try (InputStream input = context.getContentResolver().openInputStream(uri)) {
                if (input == null) {
                    throw new IOException("无法读取插件文件");
                }
                copyLimited(input, temporaryFile, MAX_ARCHIVE_SIZE);
            }
            // 导入的插件默认启用，覆盖同名插件的旧版本（含已禁用的那份）
            PluginDescriptor descriptor = readDescriptor(temporaryFile, expectedId, true);
            deleteRecursively(new File(pluginFilesDir, joinedName(expectedId, false)));
            copyFile(temporaryFile, destination);
            deleteRecursively(new File(BEnvironmentX.PrivateRoot.Cache.getDir(), descriptor.id));
            deleteCachedArchives(descriptor.id);
            syncInstalledPlugins(context);
            return descriptor;
        } finally {
            temporaryFile.delete();
        }
    }

    public static synchronized void removePlugin(Context context, String id) throws IOException {
        if (!isValidId(id)) {
            throw new IOException("无效的插件 ID");
        }
        File pluginFilesDir = getPluginFilesDir(context);
        deleteRecursively(new File(pluginFilesDir, joinedName(id, true)));
        deleteRecursively(new File(pluginFilesDir, joinedName(id, false)));
        deleteCachedArchives(id);
        deleteRecursively(new File(BEnvironmentX.PrivateRoot.Cache.getDir(), id));
    }

    public static synchronized void syncInstalledPlugins(Context context) {
        File sourceDir = getPluginFilesDir(context);
        File cacheDir = getCachedPluginsDir();
        if (!cacheDir.isDirectory() && !cacheDir.mkdirs()) {
            Log.e(TAG, "Unable to create plugin cache directory: " + cacheDir);
            return;
        }
        File[] sourceArchives = sourceDir.listFiles(
                (dir, name) -> name.endsWith(ARCHIVE_SUFFIX) || name.endsWith(ARCHIVE_SUFFIX + DISABLED_SUFFIX));
        Set<String> activeIds = new HashSet<>();
        if (sourceArchives != null) {
            for (File source : sourceArchives) {
                String id = resolveId(source.getName());
                if (id == null) {
                    continue;
                }
                if (!isEnabledArchive(source.getName())) {
                    // 被禁用的插件不同步；它残留的缓存副本会在下面的清理循环里被删掉
                    continue;
                }
                try {
                    readDescriptor(source, id, true);
                    File cached = new File(cacheDir, source.getName());
                    copyFile(source, cached);
                    deleteRecursively(new File(BEnvironmentX.PrivateRoot.Cache.getDir(), id));
                    activeIds.add(id);
                } catch (Exception e) {
                    Log.e(TAG, "Unable to stage plugin " + source.getName(), e);
                }
            }
        }
        File[] cachedArchives = cacheDir.listFiles((dir, name) -> name.endsWith(ARCHIVE_SUFFIX));
        if (cachedArchives != null) {
            for (File cached : cachedArchives) {
                String id = cached.getName().substring(0, cached.getName().length() - ARCHIVE_SUFFIX.length());
                if (!activeIds.contains(id)) {
                    // 源文件被删除或被禁用：清掉缓存副本和已解压目录
                    cached.delete();
                    if (isValidId(id)) {
                        deleteRecursively(new File(BEnvironmentX.PrivateRoot.Cache.getDir(), id));
                    }
                }
            }
        }
    }

    public static synchronized void loadPlugins(File cacheDir) {
        File archivesDir = new File(cacheDir, "plugins");
        // 只扫 .zip：被禁用的插件是 <id>.zip.disable，天然不会被加载
        File[] archives = archivesDir.listFiles((dir, name) -> name.endsWith(ARCHIVE_SUFFIX));
        if (archives == null || archives.length == 0) {
            return;
        }
        List<File> orderedArchives = new ArrayList<>();
        Collections.addAll(orderedArchives, archives);
        Collections.sort(orderedArchives, Comparator.comparing(File::getName));
        for (File archive : orderedArchives) {
            String id = resolveId(archive.getName());
            if (!isValidId(id)) {
                Log.w(TAG, "Ignoring plugin archive with invalid filename: " + archive.getName());
                continue;
            }
            if (containsLoaded(id)) {
                continue;
            }
            File pluginDir = new File(cacheDir, id);
            try {
                PluginDescriptor descriptor = readDescriptor(archive, id, true);
                deleteRecursively(pluginDir);
                extractArchive(archive, pluginDir);
                makePluginNativeLibrariesReadOnly(new File(pluginDir, "lib"));
                File dexFile = new File(pluginDir, descriptor.dex);
                if (!dexFile.isFile()) {
                    throw new IOException("Plugin dex is missing: " + descriptor.dex);
                }
                try {
                    FileUtils.chmod(dexFile.getAbsolutePath(), FileUtils.FileMode.MODE_IRUSR
                            | FileUtils.FileMode.MODE_IRGRP | FileUtils.FileMode.MODE_IROTH);
                } catch (Exception e) {
                    throw new IOException("Unable to make plugin dex read-only", e);
                }
                File optimizedDir = new File(pluginDir, "odex");
                if (!optimizedDir.isDirectory() && !optimizedDir.mkdirs()) {
                    throw new IOException("Unable to create plugin optimized directory");
                }
                String nativePath = pluginDir.getAbsolutePath() + File.pathSeparator
                        + new File(pluginDir, "lib/arm64-v8a").getAbsolutePath();
                DexClassLoader classLoader = new DexClassLoader(dexFile.getAbsolutePath(),
                        optimizedDir.getAbsolutePath(), nativePath, BlackBoxPlugin.class.getClassLoader());
                Class<?> entryClass = classLoader.loadClass(descriptor.mainClass);
                if (!BlackBoxPlugin.class.isAssignableFrom(entryClass)) {
                    throw new IOException("Plugin entry must implement BlackBoxPlugin");
                }
                BlackBoxPlugin plugin = (BlackBoxPlugin) entryClass.getDeclaredConstructor().newInstance();
                if (plugin.onLoad(pluginDir)) {
                    LOADED_PLUGINS.add(new LoadedPlugin(descriptor.id, plugin));
                    Log.i(TAG, "Loaded plugin " + descriptor.id);
                } else {
                    Log.i(TAG, "Plugin declined loading: " + descriptor.id);
                }
            } catch (Throwable e) {
                deleteRecursively(pluginDir);
                Log.e(TAG, "Failed to load plugin " + archive.getName(), e);
            }
        }
    }

    public static synchronized void dispatchEvent(PluginEvent event, Object... args) {
        for (LoadedPlugin loadedPlugin : new ArrayList<>(LOADED_PLUGINS)) {
            try {
                loadedPlugin.plugin.onEvent(event, args);
            } catch (Throwable e) {
                Log.e(TAG, "Plugin " + loadedPlugin.id + " failed handling " + event, e);
            }
        }
    }

    private static File getCachedPluginsDir() {
        return new File(BEnvironmentX.PrivateRoot.Cache.getDir(), "plugins");
    }

    /**
     * 归档文件名 -> 插件 ID：去掉 {@code .zip}，被禁用的再去掉 {@code .disable}。
     * 文件名不合法时返回 {@code null}。
     */
    private static String resolveId(String fileName) {
        if (fileName == null) {
            return null;
        }
        String name = fileName;
        if (name.endsWith(ARCHIVE_SUFFIX + DISABLED_SUFFIX)) {
            name = name.substring(0, name.length() - DISABLED_SUFFIX.length());
        }
        if (!name.endsWith(ARCHIVE_SUFFIX)) {
            return null;
        }
        String id = name.substring(0, name.length() - ARCHIVE_SUFFIX.length());
        return isValidId(id) ? id : null;
    }

    /** {@code <id>.zip} 或 {@code <id>.zip.disable} */
    private static String joinedName(String id, boolean enabled) {
        return enabled ? id + ARCHIVE_SUFFIX : id + ARCHIVE_SUFFIX + DISABLED_SUFFIX;
    }

    private static boolean isEnabledArchive(String fileName) {
        return fileName != null && fileName.endsWith(ARCHIVE_SUFFIX);
    }

    /** 删除缓存目录里该插件的归档（兼容启用 / 禁用两种文件名）。 */
    private static void deleteCachedArchives(String id) {
        File cacheDir = getCachedPluginsDir();
        new File(cacheDir, joinedName(id, true)).delete();
        new File(cacheDir, joinedName(id, false)).delete();
    }

    private static boolean containsLoaded(String id) {
        for (LoadedPlugin loadedPlugin : LOADED_PLUGINS) {
            if (loadedPlugin.id.equals(id)) {
                return true;
            }
        }
        return false;
    }

    private static void makePluginNativeLibrariesReadOnly(File directory) throws IOException {
        if (!directory.exists()) {
            return;
        }
        if (!directory.isDirectory()) {
            throw new IOException("Plugin lib path is not a directory");
        }
        File[] files = directory.listFiles();
        if (files == null) {
            throw new IOException("Unable to list plugin native libraries");
        }
        for (File file : files) {
            if (file.isDirectory()) {
                makePluginNativeLibrariesReadOnly(file);
            } else if (file.isFile() && file.getName().endsWith(".so")) {
                try {
                    FileUtils.chmod(file.getAbsolutePath(), FileUtils.FileMode.MODE_IRUSR
                            | FileUtils.FileMode.MODE_IXUSR | FileUtils.FileMode.MODE_IRGRP
                            | FileUtils.FileMode.MODE_IXGRP | FileUtils.FileMode.MODE_IROTH
                            | FileUtils.FileMode.MODE_IXOTH);
                } catch (Exception e) {
                    throw new IOException("Unable to make plugin native library read-only: " + file, e);
                }
            }
        }
    }

    private static PluginDescriptor readDescriptor(File archive, String expectedId, boolean enabled)
            throws IOException {
        if (!isValidId(expectedId)) {
            throw new IOException("Invalid plugin ID: " + expectedId);
        }
        try (ZipFile zipFile = new ZipFile(archive)) {
            ZipEntry configEntry = zipFile.getEntry(CONFIG_FILE);
            if (configEntry == null || configEntry.isDirectory()) {
                throw new IOException("Plugin archive is missing " + CONFIG_FILE);
            }
            JSONObject json = new JSONObject(new String(readEntry(zipFile, configEntry, 65536),
                    StandardCharsets.UTF_8));
            int apiVersion = requireInteger(json, "apiVersion");
            if (apiVersion != API_VERSION) {
                throw new IOException("Unsupported plugin API version: " + apiVersion);
            }
            String id = requireString(json, "id");
            String name = requireString(json, "name");
            String description = requireString(json, "description");
            int versionCode = requireInteger(json, "versionCode");
            String dex = requireString(json, "dex");
            String mainClass = requireString(json, "mainClass");
            if (!expectedId.equals(id) || !isValidId(id)) {
                throw new IOException("Plugin ID must match archive filename: " + expectedId);
            }
            if (versionCode < 0 || !dex.matches("[A-Za-z0-9_.-]+\\.dex")
                    || !mainClass.matches("[A-Za-z_$][A-Za-z0-9_$]*(\\.[A-Za-z_$][A-Za-z0-9_$]*)+")) {
                throw new IOException("Invalid plugin metadata");
            }
            ZipEntry dexEntry = zipFile.getEntry(dex);
            if (dexEntry == null || dexEntry.isDirectory()) {
                throw new IOException("Plugin archive is missing dex file: " + dex);
            }
            return new PluginDescriptor(apiVersion, id, name, description, versionCode, dex, mainClass, enabled);
        } catch (org.json.JSONException e) {
            throw new IOException("Invalid plugin configuration", e);
        }
    }

    private static int requireInteger(JSONObject json, String key) throws IOException {
        Object value = json.opt(key);
        if (!(value instanceof Integer)) {
            throw new IOException("Plugin field must be an integer: " + key);
        }
        return (Integer) value;
    }

    private static String requireString(JSONObject json, String key) throws IOException {
        Object value = json.opt(key);
        if (!(value instanceof String) || ((String) value).trim().isEmpty()) {
            throw new IOException("Plugin field must be a non-empty string: " + key);
        }
        return (String) value;
    }

    private static byte[] readEntry(ZipFile zipFile, ZipEntry entry, int maximumSize) throws IOException {
        try (InputStream input = zipFile.getInputStream(entry)) {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            int total = 0;
            int count;
            while ((count = input.read(buffer)) != -1) {
                total += count;
                if (total > maximumSize) {
                    throw new IOException("Plugin configuration is too large");
                }
                output.write(buffer, 0, count);
            }
            return output.toByteArray();
        }
    }

    private static void extractArchive(File archive, File destination) throws IOException {
        if (!destination.isDirectory() && !destination.mkdirs()) {
            throw new IOException("Unable to create plugin directory");
        }
        String destinationPath = destination.getCanonicalPath() + File.separator;
        long totalBytes = 0;
        try (ZipInputStream input = new ZipInputStream(new BufferedInputStream(new FileInputStream(archive)))) {
            ZipEntry entry;
            byte[] buffer = new byte[8192];
            while ((entry = input.getNextEntry()) != null) {
                String entryName = entry.getName();
                if (entryName.startsWith("/") || entryName.startsWith("\\") || entryName.contains("\\")) {
                    throw new IOException("Invalid path in plugin archive");
                }
                File outputFile = new File(destination, entryName);
                String outputPath = outputFile.getCanonicalPath();
                if (!outputPath.startsWith(destinationPath)) {
                    throw new IOException("Plugin archive contains path traversal");
                }
                if (entry.isDirectory()) {
                    if (!outputFile.isDirectory() && !outputFile.mkdirs()) {
                        throw new IOException("Unable to create plugin subdirectory");
                    }
                    continue;
                }
                File parent = outputFile.getParentFile();
                if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                    throw new IOException("Unable to create plugin subdirectory");
                }
                try (BufferedOutputStream output = new BufferedOutputStream(new FileOutputStream(outputFile))) {
                    int count;
                    while ((count = input.read(buffer)) != -1) {
                        totalBytes += count;
                        if (totalBytes > MAX_EXTRACTED_SIZE) {
                            throw new IOException("Plugin archive expands beyond the size limit");
                        }
                        output.write(buffer, 0, count);
                    }
                }
            }
        }
    }

    private static String getDisplayName(ContentResolver resolver, Uri uri) {
        try (Cursor cursor = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int index = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (index >= 0) {
                    return cursor.getString(index);
                }
            }
        } catch (Exception ignored) {
        }
        String lastPathSegment = uri.getLastPathSegment();
        return lastPathSegment == null ? null : lastPathSegment;
    }

    private static boolean isValidId(String id) {
        return id != null && id.matches("[A-Za-z][A-Za-z0-9_.-]*");
    }

    private static void copyLimited(InputStream input, File destination, long maximumSize) throws IOException {
        long total = 0;
        try (BufferedInputStream source = new BufferedInputStream(input);
                BufferedOutputStream output = new BufferedOutputStream(new FileOutputStream(destination))) {
            byte[] buffer = new byte[8192];
            int count;
            while ((count = source.read(buffer)) != -1) {
                total += count;
                if (total > maximumSize) {
                    throw new IOException("插件 ZIP 超过大小限制");
                }
                output.write(buffer, 0, count);
            }
        }
    }

    private static void copyFile(File source, File destination) throws IOException {
        File parent = destination.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
            throw new IOException("Unable to create plugin directory");
        }
        try (InputStream input = new FileInputStream(source);
                BufferedOutputStream output = new BufferedOutputStream(new FileOutputStream(destination))) {
            byte[] buffer = new byte[8192];
            int count;
            while ((count = input.read(buffer)) != -1) {
                output.write(buffer, 0, count);
            }
        }
    }

    private static void deleteRecursively(File file) {
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children != null) {
                for (File child : children) {
                    deleteRecursively(child);
                }
            }
        }
        file.delete();
    }

    private static final class LoadedPlugin {
        final String id;
        final BlackBoxPlugin plugin;

        LoadedPlugin(String id, BlackBoxPlugin plugin) {
            this.id = id;
            this.plugin = plugin;
        }
    }
}