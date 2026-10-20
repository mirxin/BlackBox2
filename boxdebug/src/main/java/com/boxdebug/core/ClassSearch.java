package com.boxdebug.core;

import android.app.Application;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import org.luckypray.dexkit.DexKitBridge;
import org.luckypray.dexkit.result.ClassData;
import org.luckypray.dexkit.result.FieldData;
import org.luckypray.dexkit.result.MethodData;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

import xin.micro.blackbox.dexkit.DexKitCompat;

/** 用 DexKit 按完整类名精确查找类，并列出类中声明的方法和字段。 */
public final class ClassSearch {

    private static final String TAG = "BoxDebugClassSearch";

    /** 默认排除的系统 / 框架包，避免误搜进 Android 和 Kotlin 运行时。 */
    private static final String[] EXCLUDED_PREFIXES = {
            "android.",
            "androidx.",
            "com.android.",
            "dalvik.",
            "java.",
            "javax.",
            "kotlin.",
            "kotlinx.",
            "libcore.",
            "sun."
    };

    public interface Callback {
        void onResult(Result result, String error);
    }

    public static final class Member {
        public final boolean method;
        public final MethodData methodData;
        public final FieldData fieldData;
        public final String title;
        public final String subtitle;
        public final String fullSignature;

        private Member(MethodData methodData, FieldData fieldData, String title,
                       String subtitle, String fullSignature) {
            this.method = methodData != null;
            this.methodData = methodData;
            this.fieldData = fieldData;
            this.title = title;
            this.subtitle = subtitle;
            this.fullSignature = fullSignature;
        }

        public String key() {
            return method ? methodData.getDescriptor() : fieldData.getDescriptor();
        }
    }

    public static final class Result {
        public final String packageName;
        public final String className;
        public final String fullName;
        public final ClassData classData;
        public final List<Member> members;
        public final int methodCount;
        public final int fieldCount;

        private Result(String packageName, String className, String fullName,
                       ClassData classData, List<Member> members, int methodCount,
                       int fieldCount) {
            this.packageName = packageName;
            this.className = className;
            this.fullName = fullName;
            this.classData = classData;
            this.members = Collections.unmodifiableList(members);
            this.methodCount = methodCount;
            this.fieldCount = fieldCount;
        }
    }

    private final Application application;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService executor = Executors.newSingleThreadExecutor(runnable -> {
        Thread thread = new Thread(runnable, "boxdebug-dexkit");
        thread.setDaemon(true);
        return thread;
    });
    private final AtomicInteger requestCounter = new AtomicInteger();

    private volatile DexKitBridge bridge;

    public ClassSearch(Application application) {
        this.application = application;
    }

    public void search(String input, Callback callback) {
        int requestId = requestCounter.incrementAndGet();
        executor.execute(() -> {
            try {
                Parsed parsed = parse(input);
                if (parsed.error != null) {
                    postError(requestId, callback, parsed.error);
                    return;
                }
                if (isExcluded(parsed.fullName)) {
                    postError(requestId, callback, "该类属于系统 / 框架包，已按默认规则排除："
                            + parsed.fullName);
                    return;
                }

                DexKitBridge dexKit = getBridge();
                ClassData classData = dexKit.getClassData(parsed.fullName);
                if (classData == null) {
                    postError(requestId, callback, "没有找到 " + parsed.fullName);
                    return;
                }

                Result result = buildResult(parsed, classData);
                mainHandler.post(() -> {
                    if (requestId == requestCounter.get()) {
                        callback.onResult(result, null);
                    }
                });
            } catch (Throwable error) {
                Log.w(TAG, "class search failed", error);
                postError(requestId, callback, "搜索失败: " + shortMessage(error));
            }
        });
    }

    private Result buildResult(Parsed parsed, ClassData classData) {
        List<Member> members = new ArrayList<>();
        int methodCount = 0;
        int fieldCount = 0;

        for (MethodData methodData : classData.getMethods()) {
            if (methodData.isStaticInitializer()) {
                continue;
            }
            String params = TypeNames.joinSimple(methodData.getParamTypeNames());
            String title = (methodData.isConstructor()
                    ? TypeNames.simple(methodData.getDeclaredClassName())
                    : methodData.getMethodName()) + "(" + params + ")";
            String subtitle = methodData.isConstructor()
                    ? "构造方法"
                    : TypeNames.simple(methodData.getReturnTypeName());
            members.add(new Member(methodData, null, title, subtitle, methodData.toString()));
            methodCount++;
        }

        for (FieldData fieldData : classData.getFields()) {
            String title = fieldData.getFieldName();
            String subtitle = TypeNames.simple(fieldData.getTypeName());
            members.add(new Member(null, fieldData, title, subtitle, fieldData.toString()));
            fieldCount++;
        }

        return new Result(parsed.packageName, parsed.className, classData.getName(),
                classData, members, methodCount, fieldCount);
    }

    private DexKitBridge getBridge() {
        DexKitBridge local = bridge;
        if (local != null) {
            return local;
        }
        synchronized (this) {
            if (bridge == null) {
                if (!DexKitCompat.loadLibrary()) {
                    throw new IllegalStateException("libdexkit.so 不可用，请检查宿主是否打包了 DexKit");
                }
                bridge = DexKitCompat.createForApplication(application);
            }
            return bridge;
        }
    }

    private static Parsed parse(String input) {
        String value = input == null ? "" : input.trim();
        if (value.isEmpty()) {
            return Parsed.error("请输入 PackageName.ClassName");
        }
        if (value.startsWith("L") && value.endsWith(";") && value.length() > 2) {
            value = value.substring(1, value.length() - 1).replace('/', '.');
        }
        int dot = value.lastIndexOf('.');
        if (dot <= 0 || dot == value.length() - 1) {
            return Parsed.error("格式错误，请输入 PackageName.ClassName，例如 com.example.abc");
        }
        String packageName = value.substring(0, dot);
        String className = value.substring(dot + 1);
        if (packageName.isEmpty() || className.isEmpty()) {
            return Parsed.error("格式错误，请输入 PackageName.ClassName，例如 com.example.abc");
        }
        return new Parsed(packageName, className, value, null);
    }

    private static boolean isExcluded(String fullName) {
        for (String prefix : EXCLUDED_PREFIXES) {
            if (fullName.startsWith(prefix)) {
                return true;
            }
        }
        return false;
    }

    private void postError(int requestId, Callback callback, String message) {
        mainHandler.post(() -> {
            if (requestId == requestCounter.get()) {
                callback.onResult(null, message);
            }
        });
    }

    private static String shortMessage(Throwable error) {
        String message = error.getMessage();
        return message == null || message.isEmpty()
                ? error.getClass().getSimpleName()
                : message;
    }

    private static final class Parsed {
        final String packageName;
        final String className;
        final String fullName;
        final String error;

        Parsed(String packageName, String className, String fullName, String error) {
            this.packageName = packageName;
            this.className = className;
            this.fullName = fullName;
            this.error = error;
        }

        static Parsed error(String message) {
            return new Parsed("", "", "", message);
        }
    }
}
