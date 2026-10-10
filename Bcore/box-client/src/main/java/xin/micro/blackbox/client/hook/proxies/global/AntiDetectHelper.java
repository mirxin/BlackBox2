package xin.micro.blackbox.client.hook.proxies.global;

import xin.micro.blackbox.client.config.DeviceConfig;

/**
 * Ported from the upstream snapshot's {@code service/AntiVirtualDetectProxy} (and the matching
 * helper in {@code app/BActivityThread}).
 *
 * <p>Some apps ship a {@code ContentProvider} that only exists to detect a sandbox/emulator and then
 * kills the process (Meituan Hades, Douyin SecurityGuard, generic AV/emulator detectors). BlackBox
 * installs guest providers itself in {@code BClient.installProvider}; skipping the known detection
 * providers keeps the app alive. The decision is exposed as a single predicate so the installation
 * path stays readable, and it can be disabled through
 * {@link DeviceConfig#skipAntiDetectProviders}.</p>
 */
public final class AntiDetectHelper {

    private static final String[] PATTERNS = new String[]{
            // Meituan Hades anti-cheat
            "hades", "ztuni",
            // Douyin / TikTok security
            "securityguard", "avdetector",
            // Generic anti-virtual / anti-hook detectors
            "virtualdetect", "sandboxdetect", "emulatordetect",
            "fridadetect", "hookdetect", "xposeddetect", "magiskdetect",
    };

    private AntiDetectHelper() {
    }

    public static boolean isAntiDetectProvider(String className) {
        if (className == null || className.isEmpty()) {
            return false;
        }
        if (!DeviceConfig.get().skipAntiDetectProviders) {
            return false;
        }
        String lower = className.toLowerCase();
        for (String pattern : PATTERNS) {
            if (lower.contains(pattern)) {
                return true;
            }
        }
        return false;
    }
}
