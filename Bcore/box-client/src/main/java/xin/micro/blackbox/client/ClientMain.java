package xin.micro.blackbox.client;

import android.util.Log;

import java.io.File;
import java.io.IOException;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.client.arthook.Loader;
import xin.micro.blackbox.client.plugins.PluginManager;
import xin.micro.blackbox.share.process.ProcessCore;

public class ClientMain {
    private static final String TAG = "ClientMain";
    private static ClientMain instance = new ClientMain();

    private ClientMain() {
    }

    public static ClientMain getInstance() {
        return instance;
    }

    public void init() {
        Log.i("CoreApp", "EVENT: ClientMain");

        VMCore.load();
        Loader.hookLog();
        PluginManager.loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir());
        hideArtMappings();
        hideNativeLibraryMappings();
        // int i = VMCore.testMprotectHook();// syscall hook
        Log.i(TAG, "ClientMain init completed");
    }

    private static final String[] HIDDEN_LIBRARIES = {
            "vmcore",
            "lzma",
            "dobby",
            "lsplant"
    };

    private void hideArtMappings() {
        try {
            int hooks = VMCore.installMapHider();
            Log.i(TAG, "Installed map hider with " + hooks + " hooks");
        } catch (Throwable t) {
            Log.w(TAG, "Unable to install map hider", t);
        }
    }

    private void hideNativeLibraryMappings() {
        String nativeLibraryDir = ProcessCore.getInstance().getContext()
                .getApplicationInfo().nativeLibraryDir;
        if (nativeLibraryDir == null || nativeLibraryDir.isEmpty()) {
            Log.w(TAG, "Unable to hide native mappings: native library directory is unavailable");
            return;
        }

        for (String libraryName : HIDDEN_LIBRARIES) {
            File library = new File(nativeLibraryDir, System.mapLibraryName(libraryName));
            try {
                String absolutePath = library.getCanonicalPath();
                int replacedRegions = VMCore.hideModuleMemory(absolutePath);
                Log.i(TAG, "Replaced " + replacedRegions + " " + libraryName
                        + " memory mappings for " + absolutePath);
            } catch (IOException e) {
                Log.w(TAG, "Unable to resolve " + libraryName + " library path", e);
            }
        }
    }
}
