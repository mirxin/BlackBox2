package xin.micro.blackbox.client.arthook;

import xin.micro.blackbox.utils.Reflector;

/**
 * QQ 专属调试开关。
 *
 * <p>QQ 的网络 / 连接诊断全部走 {@code com.tencent.qphone.base.util.QLog}，而 QLog 在
 * {@code UIN_REPORTLOG_LEVEL} 达到阈值之前不会把日志转发给 {@code android.util.Log}，
 * 所以默认情况下 logcat 里看不到“无网络”的真正原因。把级别拉到 100 之后，
 * QLog 的输出会进入 logcat，并被 {@link Loader#hookLog()} 打上 {@code VA-} 前缀。</p>
 */
public class QQHacker {
    public static void enableQqLogOutput(String packageName, ClassLoader classLoader) {
        if ("com.tencent.mobileqq".equals(packageName)) {
            try {
                Reflector.on("com.tencent.qphone.base.util.QLog", true, classLoader)
                        .field("UIN_REPORTLOG_LEVEL")
                        .set(100);
            } catch (Exception e) {
                e.printStackTrace();
                // ignore
            }
        }
    }
}
