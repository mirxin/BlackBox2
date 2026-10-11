package xin.micro.blackbox.client.hook.proxies.global;

import xin.micro.blackbox.client.config.DeviceConfig;

/**
 * Class-resolution policy helper.
 *
 * <p>This started as a port of the upstream snapshot's {@code service/ClassLoaderProxy} whose
 * {@code loadClass}/{@code findClass}/{@code forName} hooks never installed (it was a
 * {@code ClassInvocationStub} with an empty {@code getWho()}/{@code inject()}). A later revision
 * installed them through the lsplant bridge; that has been removed on purpose, because hooking a
 * boot-classpath static method such as {@code Class.forName} requires a native ART instrumentation
 * engine and BlackBox no longer wants that dependency.</p>
 *
 * <p>Only the part that is useful without any hook remains: a blocklist of test-only /
 * device-probing classes that must not be instantiated inside a virtual process. It is consulted by
 * {@code BClient.installProvider} before a guest provider is created, so a provider class that only
 * exists to detect a sandbox is skipped instead of killing the process. Production classes such as
 * {@code androidx.datastore.*} are deliberately <b>not</b> blocked, unlike upstream.</p>
 */
public final class ClassLoaderStub {

    private static final String[] BLOCKED_PREFIXES = new String[]{
            "org.robolectric",
            "kotlinx.coroutines.test",
            "TestMainDispatcherFactory",
            "com.mediatek.perfservice",
            "com.mediatek.powerhalmgr",
            "PerfServiceWrapper",
            "PowerHalMgrFactory",
    };

    private ClassLoaderStub() {
    }

    /**
     * Whether {@code className} must be treated as a test / device-probing class.
     *
     * <p>Honours {@link DeviceConfig#blockProblematicClasses}, so the policy can be disabled at
     * runtime.</p>
     */
    public static boolean isProblematicClass(String className) {
        if (className == null || className.isEmpty()) {
            return false;
        }
        if (!DeviceConfig.get().blockProblematicClasses) {
            return false;
        }
        for (String prefix : BLOCKED_PREFIXES) {
            if (className.contains(prefix)) {
                return true;
            }
        }
        return false;
    }
}
