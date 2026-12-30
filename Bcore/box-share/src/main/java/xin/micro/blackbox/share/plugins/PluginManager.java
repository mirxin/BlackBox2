/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.share.plugins;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.util.Log;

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
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

import dalvik.system.DexClassLoader;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.FileUtils;

/**
 * 插件管理：安装 / 卸载 / 启用停用 / 按进程类型加载 / 事件派发 / 界面注册。
 *
 * <h3>为什么在 box-share 而不是 box-client</h3>
 * <p>插件加载点已经下移到 {@link ProcessCore#init(Context)}：主进程、服务进程、虚拟应用
 * 进程各有各的插件入口，而 {@code ProcessCore} 属于 {@code box-share}（它是所有进程共用
 * 的底层模块）。因此插件 ABI 与加载器也必须住在 {@code box-share}，否则
 * {@code box-share → box-client} 会形成反向依赖。</p>
 *
 * <h3>按进程类型加载</h3>
 * <p>{@code boxplugin.json} 最多声明三个入口类，{@link #loadPlugins(Context)} 只实例化
 * <b>当前进程类型</b>对应的那一个（见 {@link PluginDescriptor#getEntryClass}）：</p>
 * <ul>
 *   <li>{@code mainEntryClass} → {@code ProcessType.Main}（宿主 UI 进程）；</li>
 *   <li>{@code serviceEntryClass} → {@code ProcessType.Server}（{@code :black}）；</li>
 *   <li>{@code clientEntryClass} → {@code ProcessType.BAppClient}（虚拟应用进程）。</li>
 * </ul>
 * <p>某个类型没有声明入口是正常情况：只是这个进程不需要该插件，宿主安静跳过。</p>
 *
 * <h3>启用状态</h3>
 * <p>禁用不改 zip 内容，只把文件名从 {@code <id>.zip} 改成 {@code <id>.zip.disable}；
 * 加载器只扫 {@code .zip}，所以被禁用的插件天然不会进任何进程。</p>
 */
public final class PluginManager {
    /**
     * 插件 ABI 版本。
     *
     * <p>2：{@code boxplugin.json} 用 {@code clientEntryClass} / {@code mainEntryClass} /
     * {@code serviceEntryClass} 取代了唯一的 {@code mainClass}，入口改成
     * {@code onLoad(PluginApi)}。1 版插件不会被加载（{@link #readDescriptor} 直接拒绝），
     * 需要按新字段重新打包。</p>
     */
    public static final int API_VERSION = 2;
    private static final String TAG = "BlackBoxPlugin";
    private static final String CONFIG_FILE = "boxplugin.json";
    private static final String ARCHIVE_SUFFIX = ".zip";
    /** 禁用插件的做法：只把文件名改成本值后缀，见类注释。 */
    public static final String DISABLED_SUFFIX = ".disable";
    /** 插件私有数据目录（升级不清空），位于 {@code <virtual>/cache/plugin-data/<id>/}。 */
    private static final String DATA_DIR_NAME = "plugin-data";
    private static final long MAX_ARCHIVE_SIZE = 128L * 1024L * 1024L;
    private static final long MAX_EXTRACTED_SIZE = 256L * 1024L * 1024L;
    /** 入口类名必须是带包名的全限定名（与 readDescriptor 的正则一致）。 */
    private static final String CLASS_NAME_PATTERN = "[A-Za-z_$][A-Za-z0-9_$]*(\\.[A-Za-z_$][A-Za-z0-9_$]*)+";

    private static final List<LoadedPlugin> LOADED_PLUGINS = new ArrayList<>();
    /**
     * 虚拟应用进程的「延迟加载」上下文。
     *
     * <p>{@link ProcessCore#init(Context)} 在 {@code BAppClient} 里跑得比
     * {@code VMCore.load()} 早，而插件（kirito 用 LSPlant）在 {@code onLoad} 里就可能需要
     * native 已就绪。所以这里不立即加载，而是记下 Context，等<b>第一次事件派发</b>时再加载
     * —— 那时 {@code ClientCore.init()} 早已把 libvmcore 加载完。</p>
     */
    private static volatile Context pendingClientLoadContext;
    /** 插件 id → 主进程里注册的界面；只在 ProcessType.Main 里会有内容。 */
    private static final Map<String, PluginUiPage> UI_PAGES = new LinkedHashMap<>();

    private PluginManager() {
    }

    // ------------------------------------------------------------------
    // 安装 / 卸载 / 启用（宿主 UI 调用，主进程）
    // ------------------------------------------------------------------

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
        Collections.sort(descriptors, new Comparator<PluginDescriptor>() {
            @Override
            public int compare(PluginDescriptor left, PluginDescriptor right) {
                return left.id.compareTo(right.id);
            }
        });
        return descriptors;
    }

    /**
     * 启用 / 禁用插件。只改文件名（{@code <id>.zip} &lt;-&gt; {@code <id>.zip.disable}），
     * 不动 zip 内容；禁用后 {@code syncInstalledPlugins} 会把对应缓存与已解压目录清掉，
     * 于是下次启动 {@link #loadPlugins(Context)} 不会再加载它。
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
        if (fileName == null || !fileName.toLowerCase(Locale.ROOT).endsWith(ARCHIVE_SUFFIX)) {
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
        // 卸载是「彻底删除」：连同插件私有数据一起清掉
        deleteRecursively(getPluginDataDir(id));
    }

    /**
     * 把「已启用」的插件归档从应用私有目录同步到虚拟树缓存目录
     * （{@code <virtual>/cache/plugins/*.zip}），供所有进程的加载器读取。
     *
     * <p>只有主进程会调（{@link ProcessCore#init(Context)} 里已经做了），因为只有主进程
     * 能拿到宿主 {@code filesDir}。</p>
     */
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

    // ------------------------------------------------------------------
    // 加载 / 事件（每个进程各做一次，由 ProcessCore 触发）
    // ------------------------------------------------------------------

    /**
     * 按<b>当前进程类型</b>加载插件。由 {@link ProcessCore#init(Context)} 调用，每个进程
     * 只执行一次（重复调用会因 {@link #LOADED_PLUGINS} 去重而变成空操作）。
     *
     * <p>主进程会先把宿主私有目录里的插件同步进虚拟树缓存（
     * {@link #syncInstalledPlugins(Context)}），因为其它进程读不到宿主的 {@code filesDir}。</p>
     */
    public static synchronized void loadPlugins(Context context) {
        ProcessType processType = ProcessCore.getInstance().getProcessType();
        if (processType == null) {
            Log.w(TAG, "Process type is unknown, plugins are not loaded");
            return;
        }
        if (processType == ProcessType.BAppClient) {
            // 见 pendingClientLoadContext 的注释：等 native 就绪后再加载
            pendingClientLoadContext = context;
            return;
        }
        if (processType == ProcessType.Main && context != null) {
            // 主进程是「插件安装目录 → 虚拟树缓存」的唯一同步点，必须在扫描前做
            syncInstalledPlugins(context);
        }
        loadPluginsFor(context, processType);
    }

    /**
     * 虚拟应用进程的延迟加载：在第一次派发事件时补上（那时 VMCore 已加载完）。
     * 重复调用是空操作（{@code LOADED_PLUGINS} 去重）。
     */
    private static void ensureClientPluginsLoaded() {
        Context context = pendingClientLoadContext;
        if (context == null) {
            return;
        }
        pendingClientLoadContext = null;
        loadPluginsFor(context, ProcessType.BAppClient);
    }

    /**
     * 只加载某个进程类型的插件（测试 / 诊断入口，正常流程走
     * {@link #loadPlugins(Context)}）。
     */
    public static synchronized void loadPluginsFor(Context context, ProcessType processType) {
        File cacheDir = BEnvironmentX.PrivateRoot.Cache.getDir();
        File archivesDir = new File(cacheDir, "plugins");
        // 只扫 .zip：被禁用的插件是 <id>.zip.disable，天然不会被加载
        File[] archives = archivesDir.listFiles((dir, name) -> name.endsWith(ARCHIVE_SUFFIX));
        if (archives == null || archives.length == 0) {
            return;
        }
        List<File> orderedArchives = new ArrayList<>();
        Collections.addAll(orderedArchives, archives);
        Collections.sort(orderedArchives, new Comparator<File>() {
            @Override
            public int compare(File left, File right) {
                return left.getName().compareTo(right.getName());
            }
        });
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
                String entryClassName = descriptor.getEntryClass(processType);
                if (entryClassName == null) {
                    // 插件没为本进程声明入口：正常情况，安静跳过（不写日志刷屏）
                    continue;
                }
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
                // 父加载器用 BlackBoxPlugin 的加载器（宿主的），这样插件里的
                // BlackBoxPlugin / PluginApi / PluginEvent 与宿主的是同一份类型。
                DexClassLoader classLoader = new DexClassLoader(dexFile.getAbsolutePath(),
                        optimizedDir.getAbsolutePath(), nativePath, BlackBoxPlugin.class.getClassLoader());
                Class<?> entryClass = classLoader.loadClass(entryClassName);
                if (!BlackBoxPlugin.class.isAssignableFrom(entryClass)) {
                    throw new IOException("Plugin entry must implement BlackBoxPlugin: " + entryClassName);
                }
                BlackBoxPlugin plugin = (BlackBoxPlugin) entryClass.getDeclaredConstructor().newInstance();
                PluginApi api = new PluginApi(descriptor, pluginDir, context, processType);
                if (plugin.onLoad(api)) {
                    LOADED_PLUGINS.add(new LoadedPlugin(descriptor.id, plugin));
                    Log.i(TAG, "Loaded plugin " + descriptor.id + " (" + processType + ')');
                } else {
                    Log.i(TAG, "Plugin declined loading in " + processType + ": " + descriptor.id);
                }
            } catch (Throwable e) {
                deleteRecursively(pluginDir);
                Log.e(TAG, "Failed to load plugin " + archive.getName() + " in " + processType, e);
            }
        }
    }

    public static synchronized void dispatchEvent(PluginEvent event, Object... args) {
        // 虚拟应用进程的插件在第一次派发事件时才真正加载（此时 VMCore 已就绪）
        ensureClientPluginsLoaded();
        // 空列表时直接返回：这些事件在虚拟应用的每次 bind 里都会走一遍
        if (LOADED_PLUGINS.isEmpty()) {
            return;
        }
        for (LoadedPlugin loadedPlugin : new ArrayList<>(LOADED_PLUGINS)) {
            try {
                loadedPlugin.plugin.onEvent(event, args);
            } catch (Throwable e) {
                Log.e(TAG, "Plugin " + loadedPlugin.id + " failed handling " + event, e);
            }
        }
    }

    /** 当前进程已加载的插件 id（调试 / UI 展示用）。 */
    public static synchronized List<String> getLoadedPluginIds() {
        List<String> ids = new ArrayList<>(LOADED_PLUGINS.size());
        for (LoadedPlugin loadedPlugin : LOADED_PLUGINS) {
            ids.add(loadedPlugin.id);
        }
        return ids;
    }

    /** 某个插件是否已在本进程加载。 */
    public static synchronized boolean isLoaded(String id) {
        return containsLoaded(id);
    }

    // ------------------------------------------------------------------
    // 界面注册（主进程）
    // ------------------------------------------------------------------

    /**
     * 登记一个插件界面（由 {@link PluginApi#registerUi(PluginUiPage)} 调用）。
     *
     * <p>同一个插件重复注册会覆盖前一份（插件重载时不必先注销）。</p>
     */
    static synchronized boolean registerUiPage(String pluginId, PluginUiPage page) {
        if (pluginId == null || page == null) {
            return false;
        }
        UI_PAGES.put(pluginId, page);
        return true;
    }

    /** 已注册的插件界面，按注册顺序。 */
    static synchronized List<PluginUiPage> getUiPages() {
        return Collections.unmodifiableList(new ArrayList<>(UI_PAGES.values()));
    }

    /** 某个插件注册的界面；没注册返回 {@code null}。 */
    public static synchronized PluginUiPage getUiPage(String pluginId) {
        return pluginId == null ? null : UI_PAGES.get(pluginId);
    }

    /** 有界面的插件 id 列表（宿主列表页据此显示「进入」入口）。 */
    public static synchronized List<String> getPluginIdsWithUi() {
        return new ArrayList<>(UI_PAGES.keySet());
    }

    // ------------------------------------------------------------------
    // 目录
    // ------------------------------------------------------------------

    /** 插件私有数据目录：{@code <virtual>/cache/plugin-data/<id>/}，插件升级不会清空。 */
    public static File getPluginDataDir(String pluginId) {
        return new File(new File(BEnvironmentX.PrivateRoot.Cache.getDir(), DATA_DIR_NAME), pluginId);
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
                throw new IOException("Unsupported plugin API version: " + apiVersion
                        + " (this build accepts " + API_VERSION
                        + "; old plugins used mainClass and must be rebuilt)");
            }
            String id = requireString(json, "id");
            String name = requireString(json, "name");
            String description = requireString(json, "description");
            int versionCode = requireInteger(json, "versionCode");
            String dex = requireString(json, "dex");
            // 三个入口都可空，但至少得有一个 —— 否则这个插件在任何进程里都不会被加载
            String clientEntryClass = optEntryClass(json, "clientEntryClass");
            String mainEntryClass = optEntryClass(json, "mainEntryClass");
            String serviceEntryClass = optEntryClass(json, "serviceEntryClass");
            if (clientEntryClass == null && mainEntryClass == null && serviceEntryClass == null) {
                throw new IOException("Plugin declares no entry class "
                        + "(clientEntryClass / mainEntryClass / serviceEntryClass are all missing)");
            }
            if (!expectedId.equals(id) || !isValidId(id)) {
                throw new IOException("Plugin ID must match archive filename: " + expectedId);
            }
            if (versionCode < 0 || !dex.matches("[A-Za-z0-9_.-]+\\.dex")) {
                throw new IOException("Invalid plugin metadata");
            }
            ZipEntry dexEntry = zipFile.getEntry(dex);
            if (dexEntry == null || dexEntry.isDirectory()) {
                throw new IOException("Plugin archive is missing dex file: " + dex);
            }
            return new PluginDescriptor(apiVersion, id, name, description, versionCode, dex,
                    clientEntryClass, mainEntryClass, serviceEntryClass, enabled);
        } catch (org.json.JSONException e) {
            throw new IOException("Invalid plugin configuration", e);
        }
    }

    /**
     * 读一个可空入口字段。缺失 / 空串 / JSON null 都返回 {@code null}（= 该进程不加载本插件）；
     * 写了但不是合法类名则报错（避免「打错字导致插件静默不生效」）。
     */
    private static String optEntryClass(JSONObject json, String key) throws IOException {
        Object value = json.opt(key);
        if (value == null || value == JSONObject.NULL) {
            return null;
        }
        if (!(value instanceof String)) {
            throw new IOException("Plugin field must be a string: " + key);
        }
        String className = ((String) value).trim();
        if (className.isEmpty()) {
            return null;
        }
        if (!className.matches(CLASS_NAME_PATTERN)) {
            throw new IOException("Invalid entry class name in " + key + ": " + className);
        }
        return className;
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
