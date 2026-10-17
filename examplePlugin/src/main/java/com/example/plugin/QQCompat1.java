package com.example.plugin;

import android.app.Application;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.text.SimpleDateFormat;
import java.util.HashMap;
import java.util.UUID;
import java.util.concurrent.atomic.AtomicBoolean;

import xin.micro.blackbox.lsplant.HookCallback;
import xin.micro.blackbox.lsplant.HookHandle;
import xin.micro.blackbox.lsplant.LSPlantHook;

/**
 * QQ V8.0.0 协议抓包 — LSPlant 版。
 *
 * <p>从 Xposed 版 {@code Main}（com.wolf.q750hook）移植而来，功能对齐：
 * <ul>
 *   <li>Hook ECDH 密钥交换（GenECDHKeyEx / set_c_pri_key / set_c_pub_key / set_g_share_key）</li>
 *   <li>Hook SessionKey（WloginAllSigInfo.put_siginfo）</li>
 *   <li>Fix Tea Rand（oicq.wlogin_sdk.tools.b.b → 50）</li>
 *   <li>Hook SessionKey 有效期（tlv_t138.get_d2_chg_time）</li>
 *   <li>开启 Native 层调试（CodecWarpper.init）</li>
 *   <li>开启 oicq.wlogin_sdk 日志（util.LOGD/LOGI/LOGW）</li>
 *   <li>开启 QLog 全局日志（QLog.d/e/i）</li>
 *   <li>Hook 数据包：nativeEncodeRequest V1/V2/V3、nativeOnReceData、msf.core.ae$a.onResponse</li>
 * </ul>
 *
 * <p><b>与 Xposed 版的关键差异</b>：Xposed 的 {@code param.setResult(x)} 会自动按
 * 原方法返回类型做拆箱/装箱；LSPlant 没有这个语义，回调返回的 {@code Object} 会被
 * 框架直接当作原方法返回值使用。因此这里必须<b>手动按原方法返回类型</b>给出正确类型的
 * 返回值，否则会触发 {@code ClassCastException} 或 {@code NullPointerException}
 * （自动拆箱 null）。下面用 {@link #safeBlockResult(Method)} 统一处理。
 */
public final class QQCompat1 {

    private static final String TAG = "QQCompat1";
    private static final String LOGTAG_PACKET = "QQCompat1-packet";

    private static final String MOBILE_QQ_PN = "com.tencent.mobileqq";

    // CodecWarpper / QLog / wlogin 类名（V8.0.0 混淆名）
    private static final String CODEC_WARPPER_CLASS = "com.tencent.qphone.base.util.CodecWarpper";
    private static final String QLOG_CLASS        = "com.tencent.qphone.base.util.QLog";
    private static final String OICQ_UTIL_CLASS   = "oicq.wlogin_sdk.tools.util";
    private static final String ECDH_CRYPT_CLASS  = "oicq.wlogin_sdk.tools.EcdhCrypt";
    private static final String TLV_T138_CLASS    = "oicq.wlogin_sdk.tlv_type.tlv_t138";
    private static final String TEA_RAND_CLASS    = "oicq.wlogin_sdk.tools.b";
    private static final String WLIGIN_SIG_CLASS  = "oicq.wlogin_sdk.request.WloginAllSigInfo";
    private static final String MSF_AE_A_CLASS    = "com.tencent.mobileqq.msf.core.ae$a";
    private static final String FROM_SERVICE_MSG  = "com.tencent.qphone.base.remote.FromServiceMsg";

    private static final AtomicBoolean sInstalled = new AtomicBoolean(false);

    private QQCompat1() {
    }

    // =====================================================================
    // 入口
    // =====================================================================

    /**
     * 用 guest 的 Application 安装全部 hook。
     *
     * @param guestApplication 访客进程的 {@code Application}（来自
     *                         {@code PluginEvent.AFTER_APPLICATION_CREATE} 的第三个参数）；
     *                         为 null 时退回插件自身的加载器（基本必然失败，仅用于兜底）。
     */
    public static void install(Application guestApplication) {
        if (sInstalled.get()) {
            return;
        }
        final ClassLoader classLoader = guestApplication != null
                && guestApplication.getClassLoader() != null
                ? guestApplication.getClassLoader()
                : QQCompat1.class.getClassLoader();

        // 只有目标包名是 QQ 才装；否则直接跳过。
        if (guestApplication != null
                && !MOBILE_QQ_PN.equals(guestApplication.getPackageName())) {
            Log.d(TAG, "not MobileQQ (" + guestApplication.getPackageName() + "), skip");
            sInstalled.set(true);
            return;
        }

        Log.i(TAG, "Hook MobileQQ Successful! (LSPlant)");

        // Hook 1: ECDH 密钥交换
        installEcdhCryptHooks(classLoader);

        // Hook 2: SessionKey
        installWloginSigInfoHook(classLoader);

        // Hook 3: Fix Tea Rand
        installTeaRandHook(classLoader);

        // Hook 4: SessionKey 有效期
        installTlvT138Hook(classLoader);

        // Hook 5: Native 层调试
        installCodecWarpperDebugHook(classLoader);

        // Hook 6: oicq.wlogin_sdk 日志
        installWloginSdkLogHooks(classLoader);

        // Hook 7: QLog 全局日志
        // installQLogHooks(classLoader);

        // Hook 8: 数据包
        installPacketHooks(classLoader);

        // Hook 9: msf.core.ae$a.onResponse
        installMsfOnResponseHook(classLoader);

        sInstalled.set(true);
        Log.i(TAG, "Add All Hooks to MobileQQ Successful");
    }

    // =====================================================================
    // Hook 1: ECDH 密钥交换
    // =====================================================================

    private static void installEcdhCryptHooks(ClassLoader classLoader) {
        // GenECDHKeyEx(String, String, String) —— before
        hookAllMethods(classLoader, ECDH_CRYPT_CLASS, "GenECDHKeyEx", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                String p2 = args.length > 1 ? (String) args[1] : null;
                String p3 = args.length > 2 ? (String) args[2] : null;
                if (p1 != null) log("GenECDHKeyEx Papam 1 len=" + p1.length() / 2 + ":" + p1);
                if (p2 != null) log("GenECDHKeyEx Papam 2 len=" + p2.length() / 2 + ":" + p2);
                if (p3 != null) log("GenECDHKeyEx Papam 3 len=" + p3.length() / 2 + ":" + p3);
                return handle.invokeOriginal(receiver, args);
            }
        });

        // set_c_pri_key(byte[]) —— 原版是 after，这里调用原方法后打印
        hookAllMethods(classLoader, ECDH_CRYPT_CLASS, "set_c_pri_key", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                Object result = handle.invokeOriginal(receiver, args);
                byte[] p1 = args.length > 0 ? (byte[]) args[0] : null;
                if (p1 != null) log("set_c_pri_key Papam 1 len=" + p1.length + ":" + bytesToHex(p1));
                return result;
            }
        });

        // set_c_pub_key(byte[]) —— after
        hookAllMethods(classLoader, ECDH_CRYPT_CLASS, "set_c_pub_key", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                Object result = handle.invokeOriginal(receiver, args);
                byte[] p1 = args.length > 0 ? (byte[]) args[0] : null;
                if (p1 != null) log("set_c_pub_key Papam 1 len=" + p1.length + ":" + bytesToHex(p1));
                return result;
            }
        });

        // set_g_share_key(byte[]) —— after
        hookAllMethods(classLoader, ECDH_CRYPT_CLASS, "set_g_share_key", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                Object result = handle.invokeOriginal(receiver, args);
                byte[] p1 = args.length > 0 ? (byte[]) args[0] : null;
                if (p1 != null) log("set_g_share_key Papam 1 len=" + p1.length + ":" + bytesToHex(p1));
                return result;
            }
        });
    }

    // =====================================================================
    // Hook 2: SessionKey（WloginAllSigInfo.put_siginfo）
    // =====================================================================

    private static void installWloginSigInfoHook(ClassLoader classLoader) {
        // 原 Xposed 签名里 args[17] 是 byte[][]，args[18] 是 long[]，args[2] 是 curr
        hookAllMethods(classLoader, WLIGIN_SIG_CLASS, "put_siginfo", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                try {
                    if (args.length > 18) {
                        byte[][] data = (byte[][]) args[17];
                        if (data != null && data.length > 13) {
                            byte[] sessionkey = data[3];
                            byte[] wtsessionticket = data[13];
                            byte[] wtsessionticketkey = data[13];
                            if (sessionkey != null) {
                                log("SessionKey len=" + sessionkey.length + ":" + bytesToHex(sessionkey));
                            }
                            log("wt session ticket:" + bytesToHex(wtsessionticket)
                                    + "|wtsessionticket key:" + bytesToHex(wtsessionticketkey));
                        }
                        long curr = args[2] instanceof Number ? ((Number) args[2]).longValue() : 0L;
                        long[] validTime = (long[]) args[18];
                        if (validTime != null && validTime.length > 6) {
                            long _D2_expire_time = validTime[5];
                            long _sid_expire_time = validTime[6];
                            long _vKey_expire_time = validTime[2];
                            long _sKey_expire_time = validTime[1];
                            long _userStWebSig_expire_time = validTime[4];
                            long _userA8_expire_time = validTime[3];
                            long _lsKey_expire_time = validTime[0];

                            log("Original" +
                                    "_D2_expire_time:" + formatTimeUnix10(_D2_expire_time + curr) + " Valid:" + _D2_expire_time + " s|" +
                                    "_sid_expire_time:" + formatTimeUnix10(_sid_expire_time + curr) + " Valid:" + _sid_expire_time + " s|" +
                                    "_vKey_expire_time:" + formatTimeUnix10(_vKey_expire_time + curr) + " Valid:" + _vKey_expire_time + " s|" +
                                    "_sKey_expire_time:" + formatTimeUnix10(_sKey_expire_time + curr) + " Valid:" + _sKey_expire_time + " s|" +
                                    "_userStWebSig_expire_time:" + formatTimeUnix10(_userStWebSig_expire_time + curr) + " Valid:" + _userStWebSig_expire_time + " s|" +
                                    "_userA8_expire_time:" + formatTimeUnix10(_userA8_expire_time + curr) + " Valid:" + _userA8_expire_time + " s|" +
                                    "_lsKey_expire_time:" + formatTimeUnix10(_lsKey_expire_time + curr) + " Valid:" + _lsKey_expire_time + " s|");
                        }
                    }
                } catch (Throwable t) {
                    Log.w(TAG, "put_siginfo log failed", t);
                }
                return handle.invokeOriginal(receiver, args);
            }
        });
    }

    // =====================================================================
    // Hook 3: Fix Tea Rand（oicq.wlogin_sdk.tools.b.b → 50）
    // =====================================================================

    private static void installTeaRandHook(ClassLoader classLoader) {
        // 原 Xposed：afterHookedMethod 里 param.setResult(50)
        // LSPlant：调原方法后强制返回 50（原方法返回 int）
        hookAllMethods(classLoader, TEA_RAND_CLASS, "b", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                handle.invokeOriginal(receiver, args); // 保持副作用（如有）
                return 50;
            }
        });
    }

    // =====================================================================
    // Hook 4: SessionKey 有效期（tlv_t138.get_d2_chg_time）
    // =====================================================================

    private static void installTlvT138Hook(ClassLoader classLoader) {
        hookAllMethods(classLoader, TLV_T138_CLASS, "get_d2_chg_time", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                Object result = handle.invokeOriginal(receiver, args);
                if (result instanceof Number) {
                    log("SessionKey Valid " + ((Number) result).intValue() + " s");
                }
                return result;
            }
        });
    }

    // =====================================================================
    // Hook 5: Native 层调试（CodecWarpper.init）
    // =====================================================================

    private static void installCodecWarpperDebugHook(ClassLoader classLoader) {
        // init(Context, boolean, boolean) —— before：把第 2 个参数改成 true
        hookAllMethods(classLoader, CODEC_WARPPER_CLASS, "init", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                if (args.length > 1 && args[1] instanceof Boolean) {
                    args[1] = Boolean.TRUE;
                    log("Open libcodecwrapperV2.so Debug Logcat Successful!");
                }
                return handle.invokeOriginal(receiver, args);
            }
        });

        // getAppid() —— after
        hookAllMethods(classLoader, CODEC_WARPPER_CLASS, "getAppid", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                Object result = handle.invokeOriginal(receiver, args);
                log("APPID==" + result);
                return result;
            }
        });
    }

    // =====================================================================
    // Hook 6: oicq.wlogin_sdk 日志
    // =====================================================================

    private static void installWloginSdkLogHooks(ClassLoader classLoader) {
        final String wloginSdkTag = "wlogin_sdk";

        // LOGD(String)
        hookAllMethods(classLoader, OICQ_UTIL_CLASS, "LOGD", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                Log.d(wloginSdkTag + getLineInfo(2), p1 == null ? "null" : p1);
                return handle.invokeOriginal(receiver, args);
            }
        });

        // LOGD(String, String)
        hookAllMethods(classLoader, OICQ_UTIL_CLASS, "LOGD", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                String p2 = args.length > 1 ? (String) args[1] : null;
                Log.d(wloginSdkTag + getLineInfo(2), p1 + ":" + p2);
                return handle.invokeOriginal(receiver, args);
            }
        });

        // LOGI(String)
        hookAllMethods(classLoader, OICQ_UTIL_CLASS, "LOGI", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                Log.i(wloginSdkTag + getLineInfo(2), p1 == null ? "null" : p1);
                return handle.invokeOriginal(receiver, args);
            }
        });

        // LOGI(String, String)
        hookAllMethods(classLoader, OICQ_UTIL_CLASS, "LOGI", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                String p2 = args.length > 1 ? (String) args[1] : null;
                Log.i(wloginSdkTag + getLineInfo(2), p1 + ":" + p2);
                return handle.invokeOriginal(receiver, args);
            }
        });

        // LOGW(String, String)
        hookAllMethods(classLoader, OICQ_UTIL_CLASS, "LOGW", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                String p2 = args.length > 1 ? (String) args[1] : null;
                Log.w(wloginSdkTag + getLineInfo(2), p1 + ":" + p2);
                return handle.invokeOriginal(receiver, args);
            }
        });

        // LOGW(String, String, String)
        hookAllMethods(classLoader, OICQ_UTIL_CLASS, "LOGW", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                String p1 = args.length > 0 ? (String) args[0] : null;
                String p2 = args.length > 1 ? (String) args[1] : null;
                String p3 = args.length > 2 ? (String) args[2] : null;
                Log.w(wloginSdkTag + getLineInfo(2), p1 + ":" + p2 + ":" + p3);
                return handle.invokeOriginal(receiver, args);
            }
        });
    }

    // =====================================================================
    // Hook 7: QLog 全局日志
    // =====================================================================

    private static void installQLogHooks(ClassLoader classLoader) {
        // d(String, int, String, Throwable)
        hookAllMethods(classLoader, QLOG_CLASS, "d", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                forwardQLog("d", args);
                return handle.invokeOriginal(receiver, args);
            }
        });
        // e(String, int, String, Throwable)
        hookAllMethods(classLoader, QLOG_CLASS, "e", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                forwardQLog("e", args);
                return handle.invokeOriginal(receiver, args);
            }
        });
        // i(String, int, String, Throwable)
        hookAllMethods(classLoader, QLOG_CLASS, "i", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                forwardQLog("i", args);
                return handle.invokeOriginal(receiver, args);
            }
        });
    }

    private static void forwardQLog(String level, Object[] args) {
        String tag = args.length > 0 ? (String) args[0] : null;
        String msg = args.length > 2 ? (String) args[2] : null;
        Throwable tr = args.length > 3 ? (Throwable) args[3] : null;
        if (tag == null) tag = "QLog";
        if (msg == null) msg = "";
        switch (level) {
            case "d": if (tr == null) Log.d(tag, msg); else Log.d(tag, msg, tr); break;
            case "e": if (tr == null) Log.e(tag, msg); else Log.e(tag, msg, tr); break;
            case "i": if (tr == null) Log.i(tag, msg); else Log.i(tag, msg, tr); break;
        }
    }

    // =====================================================================
    // Hook 8: 数据包（nativeEncodeRequest V1/V2/V3 + nativeOnReceData）
    // =====================================================================

    private static void installPacketHooks(ClassLoader classLoader) {
        // V3：int, String×5, byte[], int, int, String, byte, byte, byte[], boolean
        hookAllMethods(classLoader, CODEC_WARPPER_CLASS, "nativeEncodeRequest", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                Object result = handle.invokeOriginal(receiver, args);
                try {
                    // 按参数个数+类型判别版本：V3 有 14 个参数
                    if (args.length == 14) {
                        logSendV3(args, result);
                    } else if (args.length == 16) {
                        logSendV2(args, result);
                    } else if (args.length == 17) {
                        logSendV1(args, result);
                    }
                } catch (Throwable t) {
                    Log.w(LOGTAG_PACKET, "log nativeEncodeRequest failed", t);
                }
                return result;
            }
        });

        // nativeOnReceData(byte[], int) —— before
        hookAllMethods(classLoader, CODEC_WARPPER_CLASS, "nativeOnReceData", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                byte[] data = args.length > 0 ? (byte[]) args[0] : null;
                int i = args.length > 1 && args[1] instanceof Number
                        ? ((Number) args[1]).intValue() : 0;
                if (data != null) {
                    log(LOGTAG_PACKET, "RECEIVE DATA ->" +
                            "Buf Length:" + data.length + "|" +
                            "Buf:" + bytesToHex(data) + "|i=" + i);
                }
                return handle.invokeOriginal(receiver, args);
            }
        });
    }

    private static void logSendV3(Object[] args, Object result) {
        int requestSsoSeq = asInt(args[0]);
        String imei = asString(args[1]);
        String subscriberId = asString(args[2]);
        String revision = asString(args[3]);
        String serviceCmd = asString(args[5]);
        String msgCookie = bytesToHex((byte[]) args[6]);
        int appid = asInt(args[7]);
        int msfappid = asInt(args[8]);
        String uin = asString(args[9]);
        byte netWorkType = (byte) asInt(args[11]);
        byte[] wupBuffer = (byte[]) args[12];
        byte[] sendData = (byte[]) result;

        if (serviceCmd != null && serviceCmd.startsWith("wtlogin.")) {
            log(LOGTAG_PACKET, "SEND DATA(V3)->" +
                    "serviceCmd:" + serviceCmd + "|" +
                    "requestSsoSeq:" + requestSsoSeq + "|" +
                    "sendData Length:" + (sendData != null ? sendData.length : 0) + "|" +
                    "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                    "imei:" + imei + "|" +
                    "subscriberId:" + subscriberId + "|" +
                    "revision:" + revision + "|" +
                    "msgCookie:" + msgCookie + "|" +
                    "appid:" + appid + "|" +
                    "msfappid:" + msfappid + "|" +
                    "uin:" + uin + "|" +
                    "netWorkType:" + netWorkType + "|" +
                    "wupBuffer:" + bytesToHex(wupBuffer) + "|");
        } else {
            log(LOGTAG_PACKET, "SEND DATA(V3)->" +
                    "serviceCmd:" + serviceCmd + "|" +
                    "requestSsoSeq:" + requestSsoSeq + "|" +
                    "sendData Length:" + (sendData != null ? sendData.length : 0) + "|" +
                    "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                    "msgCookie:" + msgCookie + "|" +
                    "uin:" + uin + "|" +
                    "wupBuffer:" + bytesToHex(wupBuffer) + "|");
        }
    }

    private static void logSendV2(Object[] args, Object result) {
        int requestSsoSeq = asInt(args[0]);
        String imei = asString(args[1]);
        String subscriberId = asString(args[2]);
        String revision = asString(args[3]);
        String serviceCmd = asString(args[5]);
        String msgCookie = bytesToHex((byte[]) args[6]);
        int appid = asInt(args[7]);
        int msfappid = asInt(args[8]);
        String uin = asString(args[9]);
        byte netWorkType = (byte) asInt(args[11]);
        byte[] pbtimestamp = (byte[]) args[12];
        byte[] wupBuffer = (byte[]) args[14];
        byte[] sendData = (byte[]) result;

        if (serviceCmd != null && serviceCmd.startsWith("wtlogin.")) {
            log(LOGTAG_PACKET, "SEND DATA(V2)->" +
                    "serviceCmd:" + serviceCmd + "|" +
                    "requestSsoSeq:" + requestSsoSeq + "|" +
                    "sendData Length:" + (sendData != null ? sendData.length : 0) + "|" +
                    "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                    "imei:" + imei + "|" +
                    "subscriberId:" + subscriberId + "|" +
                    "revision:" + revision + "|" +
                    "msgCookie:" + msgCookie + "|" +
                    "appid:" + appid + "|" +
                    "msfappid:" + msfappid + "|" +
                    "uin:" + uin + "|" +
                    "netWorkType:" + netWorkType + "|" +
                    "pbtimestamp:" + bytesToHex(pbtimestamp) + "|" +
                    "wupBuffer:" + bytesToHex(wupBuffer) + "|");
        } else {
            log(LOGTAG_PACKET, "SEND DATA(V2)->" +
                    "serviceCmd:" + serviceCmd + "|" +
                    "requestSsoSeq:" + requestSsoSeq + "|" +
                    "sendData Length:" + (sendData != null ? sendData.length : 0) + "|" +
                    "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                    "msgCookie:" + msgCookie + "|" +
                    "uin:" + uin + "|" +
                    "pbtimestamp:" + bytesToHex(pbtimestamp) + "|" +
                    "wupBuffer:" + bytesToHex(wupBuffer) + "|");
        }
    }

    private static void logSendV1(Object[] args, Object result) {
        int requestSsoSeq = asInt(args[0]);
        String imei = asString(args[1]);
        String subscriberId = asString(args[2]);
        String revision = asString(args[3]);
        String serviceCmd = asString(args[5]);
        String msgCookie = bytesToHex((byte[]) args[6]);
        int appid = asInt(args[7]);
        int msfappid = asInt(args[8]);
        String uin = asString(args[9]);
        byte netWorkType = (byte) asInt(args[11]);
        byte activeNetworkIpType = (byte) asInt(args[12]);
        byte[] reserveFields = (byte[]) args[13];
        byte[] wupBuffer = (byte[]) args[15];
        byte[] sendData = (byte[]) result;

        if (serviceCmd != null && serviceCmd.startsWith("wtlogin.")) {
            log(LOGTAG_PACKET, "SEND DATA(V1)->" +
                    "serviceCmd:" + serviceCmd + "|" +
                    "requestSsoSeq:" + requestSsoSeq + "|" +
                    "sendData Length:" + (sendData != null ? sendData.length : 0) + "|" +
                    "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                    "imei:" + imei + "|" +
                    "subscriberId:" + subscriberId + "|" +
                    "revision:" + revision + "|" +
                    "msgCookie:" + msgCookie + "|" +
                    "appid:" + appid + "|" +
                    "msfappid:" + msfappid + "|" +
                    "uin:" + uin + "|" +
                    "netWorkType:" + netWorkType + "|" +
                    "activeNetworkIpType:" + activeNetworkIpType + "|" +
                    "reserveFields:" + bytesToHex(reserveFields) + "|" +
                    "wupBuffer:" + bytesToHex(wupBuffer) + "|");
        } else {
            log(LOGTAG_PACKET, "SEND DATA(V1)->" +
                    "serviceCmd:" + serviceCmd + "|" +
                    "requestSsoSeq:" + requestSsoSeq + "|" +
                    "sendData Length:" + (sendData != null ? sendData.length : 0) + "|" +
                    "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                    "msgCookie:" + msgCookie + "|" +
                    "uin:" + uin + "|" +
                    "netWorkType:" + netWorkType + "|" +
                    "activeNetworkIpType:" + activeNetworkIpType + "|" +
                    "reserveFields:" + bytesToHex(reserveFields) + "|" +
                    "wupBuffer:" + bytesToHex(wupBuffer) + "|");
        }
    }

    // =====================================================================
    // Hook 9: msf.core.ae$a.onResponse
    // =====================================================================

    private static void installMsfOnResponseHook(final ClassLoader classLoader) {
        hookAllMethods(classLoader, MSF_AE_A_CLASS, "onResponse", new HookCallback() {
            @Override
            public Object onHooked(HookHandle handle, Object receiver, Object[] args)
                    throws Throwable {
                try {
                    // int, FromServiceMsg, int, byte[]
                    Object fromServiceMsg = args.length > 1 ? args[1] : null;
                    int p3 = args.length > 2 && args[2] instanceof Number
                            ? ((Number) args[2]).intValue() : 0;
                    byte[] p4 = args.length > 3 ? (byte[]) args[3] : null;
                    if (fromServiceMsg != null) {
                        dumpFromServiceMsg(fromServiceMsg, p3, p4);
                    }
                } catch (Throwable t) {
                    Log.w(LOGTAG_PACKET, "dump onResponse failed", t);
                }
                return handle.invokeOriginal(receiver, args);
            }
        });
    }

    private static void dumpFromServiceMsg(Object fromServiceMsg, int p3, byte[] p4)
            throws Exception {
        int appId = 0, appSeq = 0, resultCode = 0, ssoSeq = 0, flag = 0;
        String errorMsg = null, serviceCmd = null, uin = null;
        byte fromVersion = 0;
        byte[] msgCookie = null, wupBuffer = null;
        Object msfCommand = null;
        HashMap attributes = null;
        android.os.Bundle extraData = null;

        for (java.lang.reflect.Field f : fromServiceMsg.getClass().getDeclaredFields()) {
            f.setAccessible(true);
            switch (f.getName()) {
                case "appId":        appId = asInt(f.get(fromServiceMsg)); break;
                case "appSeq":       appSeq = asInt(f.get(fromServiceMsg)); break;
                case "attributes":   attributes = (HashMap) f.get(fromServiceMsg); break;
                case "errorMsg":     errorMsg = asString(f.get(fromServiceMsg)); break;
                case "extraData":    extraData = (android.os.Bundle) f.get(fromServiceMsg); break;
                case "flag":         flag = asInt(f.get(fromServiceMsg)); break;
                case "fromVersion":  fromVersion = (byte) asInt(f.get(fromServiceMsg)); break;
                case "msgCookie":    msgCookie = (byte[]) f.get(fromServiceMsg); break;
                case "resultCode":   resultCode = asInt(f.get(fromServiceMsg)); break;
                case "serviceCmd":   serviceCmd = asString(f.get(fromServiceMsg)); break;
                case "ssoSeq":       ssoSeq = asInt(f.get(fromServiceMsg)); break;
                case "uin":          uin = asString(f.get(fromServiceMsg)); break;
                case "wupBuffer":    wupBuffer = (byte[]) f.get(fromServiceMsg); break;
                case "msfCommand":
                    Object mc = f.get(fromServiceMsg);
                    msfCommand = mc == null ? null : mc.toString();
                    break;
            }
        }

        log(LOGTAG_PACKET, "RECEIVE -> onResponse ->" +
                "serviceCmd:" + serviceCmd + "|" +
                "appSeq:" + appSeq + "|" +
                "ssoSeq:" + ssoSeq + "|" +
                "wupBuffer Length:" + (wupBuffer != null ? wupBuffer.length : 0) + "|" +
                "uin:" + uin + "|" +
                "resultCode:" + resultCode + "|" +
                "len:" + p3 + "|" +
                "msName:" + msfCommand + "|" +
                "errorMsg:" + errorMsg + "|" +
                "appId:" + appId + "|" +
                "flag:" + flag + "|" +
                "fromVersion:" + fromVersion + "|" +
                "msgCookie:" + bytesToHex(msgCookie) + "|" +
                "wupBuffer:" + bytesToHex(wupBuffer) + "|");
    }

    // =====================================================================
    // 工具方法
    // =====================================================================

    /** 按「类名 + 方法名」hook 该类的所有匹配重载。对应 Xposed 对每个重载分别 hook。 */
    private static void hookAllMethods(ClassLoader classLoader, String className,
                                       String methodName, HookCallback callback) {
        try {
            Class<?> clazz = Class.forName(className, false, classLoader);
            int count = 0;
            for (Method m : clazz.getDeclaredMethods()) {
                if (!m.getName().equals(methodName)) {
                    continue;
                }
                try {
                    if (LSPlantHook.isHooked(m)) {
                        continue;
                    }
                    LSPlantHook.hookMethod(m, callback);
                    count++;
                    Log.i(TAG, "hooked " + className + "." + methodName
                            + "(" + describeParams(m) + ")");
                } catch (Throwable t) {
                    Log.w(TAG, "hook " + className + "." + methodName + " failed", t);
                }
            }
            if (count == 0) {
                Log.d(TAG, "no hookable method: " + className + "." + methodName);
            }
        } catch (ClassNotFoundException e) {
            Log.d(TAG, "class not found, skip: " + className);
        } catch (Throwable t) {
            Log.w(TAG, "hookAllMethods " + className + "." + methodName + " failed", t);
        }
    }

    /**
     * 按原方法返回类型给出「安全默认值」，用于拦截时作为返回值。
     * 这是 Xposed {@code param.setResult(x)} 语义的 LSPlant 手动实现。
     */
    private static Object safeBlockResult(Method target) {
        if (target == null) return null;
        Class<?> rt = target.getReturnType();
        if (rt == void.class)    return null;
        if (rt == boolean.class) return false;
        if (rt == int.class)     return 0;
        if (rt == long.class)    return 0L;
        if (rt == short.class)   return (short) 0;
        if (rt == byte.class)    return (byte) 0;
        if (rt == char.class)    return (char) 0;
        if (rt == float.class)   return 0f;
        if (rt == double.class)  return 0d;
        return null;
    }

    private static String describeParams(Method m) {
        StringBuilder sb = new StringBuilder();
        Class<?>[] ps = m.getParameterTypes();
        for (int i = 0; i < ps.length; i++) {
            if (i > 0) sb.append(", ");
            sb.append(ps[i].getSimpleName());
        }
        if (Modifier.isStatic(m.getModifiers())) sb.append(") [static]");
        return sb.toString();
    }

    private static int asInt(Object o) {
        return o instanceof Number ? ((Number) o).intValue() : 0;
    }

    private static String asString(Object o) {
        return o == null ? null : o.toString();
    }

    public static String getLineInfo(int arg3) {
        if (arg3 < 0) return "";
        try {
            StackTraceElement v0_2 = new Throwable().getStackTrace()[arg3];
            return "[" + v0_2.getFileName() + ":" + v0_2.getLineNumber() + "]";
        } catch (Throwable t) {
            return "";
        }
    }

    public static String getStack() {
        try {
            StringBuffer sb = new StringBuffer();
            StackTraceElement[] v0_2 = new Throwable().getStackTrace();
            for (StackTraceElement ele : v0_2) {
                sb.append(ele.toString()).append("#");
            }
            return sb.toString();
        } catch (Exception e) {
            return "get stack error";
        }
    }

    final static int limit = 1023 * 3;

    public static void log(String msg) {
        log(TAG, msg);
    }

    public static void log(String tag, String msg) {
        String uuid = UUID.randomUUID().toString();
        if (msg == null) msg = "null";
        if (msg.length() > limit) {
            while (msg.length() > limit) {
                Log.i(tag, "uuid:" + uuid + ":" + msg.substring(0, limit));
                msg = msg.substring(limit);
            }
            Log.i(tag, "uuid:" + uuid + ":" + msg);
        } else {
            Log.i(tag, msg);
        }
    }

    private final static char[] hexArray = "0123456789ABCDEF".toCharArray();

    public static String bytesToHex(byte[] bytes) {
        if (bytes == null) return "null";
        char[] hexChars = new char[bytes.length * 2];
        for (int j = 0; j < bytes.length; j++) {
            int v = bytes[j] & 0xFF;
            hexChars[j * 2] = hexArray[v >>> 4];
            hexChars[j * 2 + 1] = hexArray[v & 0x0F];
        }
        return new String(hexChars);
    }

    public static String formatTimeUnix10(long timeunix) {
        SimpleDateFormat simpleDateFormat = new SimpleDateFormat("yyyy/MM/dd HH:mm:ss");
        return simpleDateFormat.format(timeunix * 1000);
    }
}