package xin.micro.blackbox.client.hook.proxies.global;

import android.os.Process;

import java.math.BigInteger;
import java.security.MessageDigest;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Derives stable, per-virtual-app identity values.
 *
 * <p>The upstream snapshot generated a fresh random Android ID on every read, which is worse than
 * leaking the host value: an ID that changes between two calls is an obvious sandbox signal. Here
 * the value is derived deterministically from the virtual package name and user id, so it is stable
 * for the lifetime of an installation while staying distinct per app and per user.</p>
 */
public final class VirtualIdentity {

    private VirtualIdentity() {
    }

    /** 64-bit Android ID rendered as the 16 lower-case hex characters the platform uses. */
    public static String androidId() {
        DeviceConfig config = DeviceConfig.get();
        if (config.hasAndroidId()) {
            return config.androidId;
        }
        return digest16(seed());
    }

    public static long androidIdLong() {
        String id = androidId();
        try {
            // Android IDs are 64-bit values rendered as hex.
            return new BigInteger(id, 16).longValue();
        } catch (Throwable ignored) {
            return 0L;
        }
    }

    public static int androidIdInt() {
        return (int) androidIdLong();
    }

    public static float androidIdFloat() {
        return androidIdInt();
    }

    /**
     * Fake IMSI ({@code getSubscriberId}). Returns {@code null} when no override is configured, so
     * callers can decide the fallback (BlackBox blanks hardware identifiers by default).
     */
    public static String subscriberIdOrNull() {
        DeviceConfig config = DeviceConfig.get();
        return config.hasSubscriberId() ? config.subscriberId : null;
    }

    private static String seed() {
        String pkg = safePackageName();
        int userId = safeUserId();
        return "blackbox:android_id:" + pkg + ":" + userId;
    }

    private static String safePackageName() {
        try {
            String pkg = BClient.getVPackageName();
            if (pkg != null && !pkg.isEmpty()) {
                return pkg;
            }
        } catch (Throwable ignored) {
        }
        try {
            String processName = BClient.getVProcessName();
            if (processName != null && !processName.isEmpty()) {
                return processName;
            }
        } catch (Throwable ignored) {
        }
        try {
            return ProcessCore.getInstance().getHostPackageName() + ":" + Process.myPid();
        } catch (Throwable ignored) {
            return "unknown:" + Process.myPid();
        }
    }

    private static int safeUserId() {
        try {
            return BClient.getUserId();
        } catch (Throwable ignored) {
            return 0;
        }
    }

    private static String digest16(String seed) {
        try {
            MessageDigest digest = MessageDigest.getInstance("SHA-1");
            byte[] bytes = digest.digest(seed.getBytes("UTF-8"));
            char[] hex = new char[16];
            final char[] digits = "0123456789abcdef".toCharArray();
            for (int i = 0; i < 8; i++) {
                int value = bytes[i] & 0xff;
                hex[i * 2] = digits[value >>> 4];
                hex[i * 2 + 1] = digits[value & 0x0f];
            }
            return new String(hex);
        } catch (Throwable ignored) {
            return "0000000000000000";
        }
    }
}
