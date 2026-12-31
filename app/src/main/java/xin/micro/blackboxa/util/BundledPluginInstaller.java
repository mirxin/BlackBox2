package xin.micro.blackboxa.util;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

import xin.micro.blackbox.share.plugins.PluginDescriptor;
import xin.micro.blackbox.share.plugins.PluginManager;

/**
 * 首次启动时把 APK 内置的 {@code assets/plugins/*.zip} 安装到宿主插件目录。
 *
 * <p>只在第一次启动（且 assets 里确实有插件）时执行一次；安装走
 * {@link PluginManager#importPlugin} 的正常校验流程。已存在的同 ID 插件会被跳过，
 * 避免覆盖用户手动安装或禁用的版本。</p>
 */
public final class BundledPluginInstaller {
    private static final String TAG = "BundledPlugins";
    private static final String ASSET_DIR = "plugins";
    private static final String ARCHIVE_SUFFIX = ".zip";
    private static final String PREF_FILE = "bundled_plugins";
    private static final String PREF_INSTALLED = "installed";
    private static final String TEMP_DIR = "bundled-plugins";

    private BundledPluginInstaller() {
    }

    /**
     * 首次启动时安装内置插件，返回本次真正安装成功的插件列表。
     * 没有内置插件或已经执行过时返回空列表。
     */
    public static List<PluginDescriptor> installOnFirstLaunch(Context context) {
        Context appContext = context.getApplicationContext() == null
                ? context : context.getApplicationContext();
        SharedPreferences preferences = appContext.getSharedPreferences(PREF_FILE, Context.MODE_PRIVATE);
        if (preferences.getBoolean(PREF_INSTALLED, false)) {
            return Collections.emptyList();
        }
        List<String> assetNames = listArchives(appContext);
        if (assetNames.isEmpty()) {
            // assets 里还没有插件，不占用「首次启动」机会：以后版本内置插件时仍能自动安装
            return Collections.emptyList();
        }

        Set<String> existingIds = new HashSet<>();
        for (PluginDescriptor plugin : PluginManager.getInstalledPlugins(appContext)) {
            existingIds.add(plugin.id);
        }

        List<PluginDescriptor> installed = new ArrayList<>();
        File tempDir = new File(appContext.getCacheDir(), TEMP_DIR);
        for (String assetName : assetNames) {
            String id = assetName.substring(0, assetName.length() - ARCHIVE_SUFFIX.length());
            if (existingIds.contains(id)) {
                continue;
            }
            File staged = new File(tempDir, assetName);
            try {
                copyAsset(appContext, ASSET_DIR + "/" + assetName, staged);
                PluginDescriptor descriptor = PluginManager.importPlugin(appContext, Uri.fromFile(staged));
                installed.add(descriptor);
                existingIds.add(descriptor.id);
            } catch (IOException | RuntimeException e) {
                Log.w(TAG, "Unable to install bundled plugin " + assetName, e);
            } finally {
                staged.delete();
            }
        }
        preferences.edit().putBoolean(PREF_INSTALLED, true).apply();
        return installed;
    }

    private static List<String> listArchives(Context context) {
        String[] names;
        try {
            names = context.getAssets().list(ASSET_DIR);
        } catch (IOException e) {
            Log.w(TAG, "Unable to list bundled plugins", e);
            return Collections.emptyList();
        }
        List<String> archives = new ArrayList<>();
        if (names != null) {
            for (String name : names) {
                if (name.endsWith(ARCHIVE_SUFFIX)
                        && !name.contains("/") && !name.contains("\\")) {
                    archives.add(name);
                }
            }
        }
        Collections.sort(archives);
        return archives;
    }

    private static void copyAsset(Context context, String assetPath, File destination) throws IOException {
        File parent = destination.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
            throw new IOException("Unable to create plugin staging directory");
        }
        try (InputStream input = context.getAssets().open(assetPath);
                OutputStream output = new FileOutputStream(destination)) {
            byte[] buffer = new byte[8192];
            int count;
            while ((count = input.read(buffer)) != -1) {
                output.write(buffer, 0, count);
            }
        }
    }
}
