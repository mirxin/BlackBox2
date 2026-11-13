package com.boxdebug;

import android.app.Application;
import android.util.Log;

import com.boxdebug.core.ClassSearch;
import com.boxdebug.core.HookRegistry;
import com.boxdebug.core.MemorySearch;
import com.boxdebug.core.NativeDebug;
import com.boxdebug.core.Storage;
import com.boxdebug.floating.DebugOverlay;
import com.boxdebug.floating.VolumeKeyWatcher;
import com.boxdebug.nativebridge.NativeBridge;

import java.io.File;

/** 每个访客进程只初始化一次：存储、DexKit 搜索、Hook 注册表、全屏浮窗和音量监听。 */
public final class DebugSession {

    private static final String TAG = "BoxDebug";
    private static volatile DebugSession instance;

    private final DebugOverlay overlay;
    private final VolumeKeyWatcher volumeKeyWatcher;

    private DebugSession(Application application, File pluginDir) {
        File stateDir = pluginDir;
        if (stateDir == null) {
            stateDir = new File(application.getFilesDir(), "boxdebug");
        }
        if (!stateDir.exists() && !stateDir.mkdirs()) {
            Log.w(TAG, "cannot create state dir " + stateDir);
        }

        // native 库失败不影响 Java 空间，只是 Native 页面会显示不可用。
        NativeBridge.load(pluginDir);

        Storage storage = new Storage(stateDir);
        HookRegistry hooks = new HookRegistry(application);
        ClassSearch classSearch = new ClassSearch(application);
        NativeDebug nativeDebug = new NativeDebug();
        MemorySearch memorySearch = new MemorySearch();
        overlay = new DebugOverlay(application, storage, classSearch, hooks, nativeDebug,
                memorySearch);
        volumeKeyWatcher = new VolumeKeyWatcher(application,
                new VolumeKeyWatcher.Listener() {
                    @Override
                    public void onVolumeUp() {
                        overlay.show();
                    }

                    @Override
                    public void onVolumeDown() {
                        overlay.hide();
                    }
                });
        volumeKeyWatcher.start();
    }

    public static void install(Application application, File pluginDir) {
        if (application == null) {
            return;
        }
        if (instance != null) {
            return;
        }
        synchronized (DebugSession.class) {
            if (instance != null) {
                return;
            }
            try {
                instance = new DebugSession(application, pluginDir);
            } catch (Throwable error) {
                Log.e(TAG, "unable to install DebugSession", error);
                return;
            }
        }
        Log.i(TAG, "DebugSession installed");
    }
}
