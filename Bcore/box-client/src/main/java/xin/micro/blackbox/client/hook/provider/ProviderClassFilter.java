package xin.micro.blackbox.client.hook.provider;

import xin.micro.blackbox.client.config.DeviceConfig;

public final class ProviderClassFilter {

    private static final String[] ANTI_DETECT_PATTERNS = {
            "hades", "ztuni",
            "securityguard", "avdetector",
            "virtualdetect", "sandboxdetect", "emulatordetect",
            "fridadetect", "hookdetect", "xposeddetect", "magiskdetect",
    };

    private static final String[] PROBLEMATIC_PREFIXES = {
            "org.robolectric",
            "kotlinx.coroutines.test",
            "TestMainDispatcherFactory",
            "com.mediatek.perfservice",
            "com.mediatek.powerhalmgr",
            "PerfServiceWrapper",
            "PowerHalMgrFactory",
    };

    private ProviderClassFilter() {
    }

    // Anti-sandbox detector providers that kill the process when instantiated.
    public static boolean isAntiDetectProvider(String className) {
        if (className == null || className.isEmpty()
                || !DeviceConfig.get().skipAntiDetectProviders) {
            return false;
        }
        String lower = className.toLowerCase();
        for (String pattern : ANTI_DETECT_PATTERNS) {
            if (lower.contains(pattern)) {
                return true;
            }
        }
        return false;
    }

    public static boolean isProblematicClass(String className) {
        if (className == null || className.isEmpty()
                || !DeviceConfig.get().blockProblematicClasses) {
            return false;
        }
        for (String prefix : PROBLEMATIC_PREFIXES) {
            if (className.contains(prefix)) {
                return true;
            }
        }
        return false;
    }
}
