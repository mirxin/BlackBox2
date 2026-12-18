package xin.micro.blackbox.client.hook.proxies.am;

import static android.content.pm.PackageManager.GET_META_DATA;

import android.app.ActivityManager;
import android.app.Application;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.IBinder;

import java.util.ArrayList;
import java.util.List;

import mirror.android.content.pm.UserInfo;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.entity.am.RunningServiceInfo;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.compat.StartActivityCompat;

/**
 * Created by Milk on 4/21/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <h3>本类在迁移后的角色</h3>
 *
 * <p>迁移到 native binder 拦截（{@code NativeBinderRegistry} + {@link BinderMethodHook}）之前，
 * 这里是 {@code MethodHook} 子类的集合，由 {@link ActivityManagerStub} 与
 * {@link ActivityTaskManagerStub} 各自 {@code addMethodHook(...)} 进自己的方法表。迁移后语义
 * 不变：本类只提供一组 {@link BinderMethodHook} 子类，<b>由那两个 stub 自己 put 到自己 hooks
 * map</b> —— 谁 put 谁就是拦截哪条描述符，同一个 hook 类可以同时挂在 {@code "activity"} 与
 * {@code "activity_task"} 上。</p>
 *
 * <h3>为什么每个 hook 都要带 service 名</h3>
 *
 * <p>native 拦截<b>拿不到目标 binder</b>：未认领的事务由 native 原样转发，{@code dispatch} 里
 * 解码出来的 {@code Object[]} 只是副本，改它不影响转发。所以「改参数后再问一次」只能由 hook
 * 自己再发一次真实调用（{@link NativeCalls}）—— 而「真实服务」在两个 stub 里名字不同
 * （{@code "activity"} / {@code "activity_task"}），必须由注册处显式传进来。</p>
 *
 * <h3>返回值约定（契约 §6.1）</h3>
 *
 * <p>{@link BinderMethodHook#beforeHook} 返回 null 且未声明 {@code returnsNullResult()} 会被判成
 * 「不拦截」→ 原样转发<b>原始</b>参数，改写白做。会「自己写回复」的 hook 因此都继承
 * {@link ForwardingHook}（它把 {@code returnsNullResult()} 覆盖成 {@code true}），需要「照旧
 * 转发」的分支一律显式 {@code askReal(...)}。</p>
 */
public final class CommonStub {
    public static final String TAG = "CommonStub";

    private CommonStub() {
    }

    public static boolean isSelf(Intent intent) {
        if (intent == null) return false;
        ComponentName component = intent.getComponent();
        if (component == null || BClient.getVPackageName() == null) return false;
        return component.getPackageName().equals(BClient.getVPackageName());
    }

    // ---------------------------------------------------------------- 启动 Activity

    public static boolean isSelf(Intent[] intent) {
        for (Intent intent1 : intent) {
            if (!isSelf(intent1)) {
                return false;
            }
        }
        return true;
    }

    /**
     * 找 {@code args} 里第一个 {@link Intent} 的位置。
     *
     * <p>新模型下 {@code beforeHook} 拿不到 {@code Method}（只有实参），而 AM 与 ATM 的
     * {@code startActivity} 签名里 Intent 的位置不同（分别为 2 和 3）。按<b>值</b>定位在这里
     * 是安全的：这些方法至多只有一个 Intent 参数。找不到时退回注册处给的下标。</p>
     */
    static int intentIndex(Object[] args, int fallback) {
        if (args != null) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent) {
                    return i;
                }
            }
        }
        return fallback;
    }

    /**
     * 找 {@code args} 里第一个 {@code Intent[]} 的位置，理由同 {@link #intentIndex}。
     */
    static int intentsIndex(Object[] args, int fallback) {
        if (args != null) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Intent[]) {
                    return i;
                }
            }
        }
        return fallback;
    }

    /**
     * 会自己写回复的 hook 的公共基类：持有 {@code ServiceManager} 里的服务名（ask-real 用），
     * 并声明「返回 null 也算截断」。
     */
    abstract static class ForwardingHook extends BinderMethodHook {
        /**
         * {@code "activity"} 或 {@code "activity_task"}。
         */
        protected final String service;

        ForwardingHook(String service) {
            this.service = service;
        }

        /**
         * 带着（可能已被就地改写过的）参数问真实服务。
         *
         * <p>等价于旧的 {@code method.invoke(who, args)}：能安全重入，因为 {@code binder_hook.c}
         * 对「同一描述符已在本线程处理中」的嵌套 {@code transact} 会直通系统服务。</p>
         */
        protected final Object askReal(String methodName, Object[] args) {
            return NativeCalls.callQuietly(service, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // ---------------------------------------------------------------- 生命周期 / 栈

    static final class StartActivity extends ForwardingHook {
        /**
         * 方法名，同时作为 ask-real 的名字。
         */
        private static final String METHOD = "startActivity";
        /**
         * {@code args} 里 Intent 的兜底下标：AM 为 2，ATM(R+) 为 3。
         */
        private final int fallbackIntentIndex;

        StartActivity(String service, int fallbackIntentIndex) {
            super(service);
            this.fallbackIntentIndex = fallbackIntentIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final int intentIndex = intentIndex(args, fallbackIntentIndex);
            if (args == null || intentIndex < 0 || intentIndex >= args.length) {
                return askReal(METHOD, args);
            }
            // 转发给系统 AMS 前先把 callingPackage 换成宿主包名，见方法注释
            MethodParameterUtils.replaceGuestCallingPackage(args);
            Object arg = args[intentIndex];
            if (!(arg instanceof Intent)) {
                return askReal(METHOD, args);
            }
            Intent intent = (Intent) arg;
            if (intent.getParcelableExtra("_VM_|_target_") != null) {
                return askReal(METHOD, args);
            }
            if (ComponentUtils.isRequestInstall(intent)) {
                // 安装包也要先把 URI 换成宿主的：访客把 APK 放进自己的虚拟目录后，
                // file:///content:// 的 authority 归访客，真实系统对宿主无授权可言。
                args[intentIndex] = FileProviderHandler.sanitizeIntent(intent);
                return askReal(METHOD, args);
            }
            String dataString = intent.getDataString();
            if (dataString != null && dataString.equals("package:" + BClient.getVPackageName())) {
                intent.setData(Uri.parse("package:" + ClientCore.getInstance().getHostPackageName()));
            }

            ResolveInfo resolveInfo = BPackageManager.get().resolveActivity(
                    intent,
                    GET_META_DATA,
                    StartActivityCompat.getResolvedType(args),
                    BClient.getUserId());
            if (resolveInfo == null) {
                // 目标应用不在虚拟环境里（系统分享面板、别的真实应用……），这次调用会
                // 直接落到真实 ATMS。Intent 里若还带着访客 provider 的 URI，系统在
                // UriGrantsManagerService 里按「authority 的 owner」查授权，宿主永远
                // 查不到，于是抛 SecurityException 把访客进程杀掉。改成宿主 FileProvider
                // 的 URI 再转发（详见 FileProviderHandler 的类注释）。
                args[intentIndex] = FileProviderHandler.sanitizeIntent(intent);
                return askReal(METHOD, args);
            }

            intent.setExtrasClassLoader(Intent.class.getClassLoader());
            BActivityManager.get().startActivityAms(BClient.getUserId(),
                    StartActivityCompat.getIntent(args),
                    StartActivityCompat.getResolvedType(args),
                    StartActivityCompat.getResultTo(args),
                    StartActivityCompat.getResultWho(args),
                    StartActivityCompat.getRequestCode(args),
                    StartActivityCompat.getFlags(args),
                    StartActivityCompat.getOptions(args));
            return 0;
        }
    }

    static final class StartActivities extends ForwardingHook {
        private static final String METHOD = "startActivities";
        /**
         * {@code args} 里 Intent[] 的兜底下标：AM 为 1，ATM(R+) 为 3。
         */
        private final int fallbackIntentsIndex;

        StartActivities(String service, int fallbackIntentsIndex) {
            super(service);
            this.fallbackIntentsIndex = fallbackIntentsIndex;
        }

        //0.6.55 resolvedTypes 临时解决
        @Override
        protected Object beforeHook(Object[] args) {
            int intentsIndex = intentsIndex(args, fallbackIntentsIndex);
            if (args == null || intentsIndex < 0 || intentsIndex >= args.length) {
                return askReal(METHOD, args);
            }
            MethodParameterUtils.replaceGuestCallingPackage(args);
            Intent[] intents = (Intent[]) args[intentsIndex];
            String[] resolvedTypes = args.length > intentsIndex + 1 && args[intentsIndex + 1] instanceof String[]
                    ? (String[]) args[intentsIndex + 1] : null;
            IBinder resultTo = args.length > intentsIndex + 2 && args[intentsIndex + 2] instanceof IBinder
                    ? (IBinder) args[intentsIndex + 2] : null;
            Bundle options = args.length > intentsIndex + 3 && args[intentsIndex + 3] instanceof Bundle
                    ? (Bundle) args[intentsIndex + 3] : null;

            if (intents == null || intents.length == 0) {
                return askReal(METHOD, args);
            }
            if (!isSelf(intents)) {
                // 透传分支：整批 intent 都要直给真实 ATMS，逐个把访客 URI 换成宿主
                // FileProvider 的 URI（理由见 FileProviderHandler 类注释）。新建数组
                // 而不是原地改，访客可能还在复用这组 Intent。
                Intent[] replaced = new Intent[intents.length];
                boolean changed = false;
                for (int i = 0; i < intents.length; i++) {
                    replaced[i] = FileProviderHandler.sanitizeIntent(intents[i]);
                    changed |= replaced[i] != intents[i];
                }
                if (changed) {
                    args[intentsIndex] = replaced;
                }
                return askReal(METHOD, args);
            }

            for (Intent intent : intents) {
                if (intent != null) {
                    intent.setExtrasClassLoader(Intent.class.getClassLoader());
                }
            }
            return BActivityManager.get().startActivities(BClient.getUserId(),
                    intents, resolvedTypes, resultTo, options);
        }
    }

    static final class ActivityResumed extends ForwardingHook {
        private static final String METHOD = "activityResumed";

        ActivityResumed(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                BActivityManager.get().onActivityResumed((IBinder) args[0]);
            }
            return askReal(METHOD, args);
        }
    }

    static final class ActivityDestroyed extends ForwardingHook {
        private static final String METHOD = "activityDestroyed";

        ActivityDestroyed(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                BActivityManager.get().onActivityDestroyed((IBinder) args[0]);
            }
            return askReal(METHOD, args);
        }
    }

    static final class FinishActivity extends ForwardingHook {
        private static final String METHOD = "finishActivity";

        FinishActivity(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                BActivityManager.get().onFinishActivity((IBinder) args[0]);
            }
            return askReal(METHOD, args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetCallingPackage}.
     *
     * <p>服务端 {@code ActivityStack} 已经记着每个虚拟 activity 的真实调用者，这里把它交给
     * 访客（系统 AMS 只认识宿主 stub）。服务端没有记录（返回 null）时退回真实服务，
     * 与迁移前的 {@code method.invoke(who, args)} 分支一致。</p>
     */
    static final class GetCallingPackage extends ForwardingHook {
        GetCallingPackage(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                String pkg = BActivityManager.get().getCallingPackage((IBinder) args[0]);
                if (pkg != null) {
                    return pkg;
                }
            }
            return askReal("getCallingPackage", args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetCallingActivity}；null 的处理同上一处。
     */
    static final class GetCallingActivity extends ForwardingHook {
        GetCallingActivity(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                ComponentName component = BActivityManager.get().getCallingActivity((IBinder) args[0]);
                if (component != null) {
                    return component;
                }
            }
            return askReal("getCallingActivity", args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetTasks}: patch the task list returned by the
     * system AMS so top/base activities point at the vapp's real activities (the system only knows
     * the host stub activities).
     */
    static final class GetTasks extends ForwardingHook {
        private static final String METHOD = "getTasks";

        GetTasks(String service) {
            super(service);
        }

        private static void patch(ActivityManager.RunningTaskInfo info) {
            try {
                ComponentName top = BActivityManager.get().getTaskTopActivity(info.id);
                if (top != null) {
                    info.topActivity = top;
                }
                ComponentName base = BActivityManager.get().getTaskBaseActivity(info.id);
                if (base != null) {
                    info.baseActivity = base;
                }
            } catch (Throwable ignored) {
                // best effort
            }
        }

        @Override
        protected Object beforeHook(Object[] args) {
            // 先问真实服务再加工：重入闸门保证这里拿到的是真实结果。
            Object result = askReal(METHOD, args);
            if (result instanceof List) {
                for (Object item : (List<?>) result) {
                    if (item instanceof ActivityManager.RunningTaskInfo) {
                        patch((ActivityManager.RunningTaskInfo) item);
                    }
                }
            }
            return result;
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetServices}: report the vapp's running
     * services (the server already rewrites process/service to the vapp) instead of the host's.
     */
    static final class GetServices extends ForwardingHook {
        GetServices(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            int maxNum = Integer.MAX_VALUE;
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                maxNum = (int) args[0];
            }
            RunningServiceInfo info = BActivityManager.get()
                    .getRunningServices(BClient.getVPackageName());
            List<android.app.ActivityManager.RunningServiceInfo> list =
                    info != null && info.runningServiceInfoList != null
                            ? info.runningServiceInfoList
                            : new ArrayList<android.app.ActivityManager.RunningServiceInfo>();
            if (maxNum > 0 && maxNum != Integer.MAX_VALUE && list.size() > maxNum) {
                return new ArrayList<>(list.subList(0, maxNum));
            }
            return list;
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.SetTaskDescription}: when the activity does
     * not provide a label/icon, fill them in from the vapp's own application info so the recents
     * screen shows the vapp rather than the host stub.
     */
    static final class SetTaskDescription extends ForwardingHook {
        private static final String METHOD = "setTaskDescription";

        SetTaskDescription(String service) {
            super(service);
        }

        private static Bitmap drawableToBitmap(Drawable drawable) {
            if (drawable == null) {
                return null;
            }
            if (drawable instanceof BitmapDrawable) {
                return ((BitmapDrawable) drawable).getBitmap();
            }
            int width = Math.max(1, drawable.getIntrinsicWidth());
            int height = Math.max(1, drawable.getIntrinsicHeight());
            Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(bitmap);
            drawable.setBounds(0, 0, canvas.getWidth(), canvas.getHeight());
            drawable.draw(canvas);
            return bitmap;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 1
                    && args[1] instanceof ActivityManager.TaskDescription) {
                ActivityManager.TaskDescription td = (ActivityManager.TaskDescription) args[1];
                String label = td.getLabel();
                Bitmap icon = td.getIcon();
                if (label == null || icon == null) {
                    Application app = BClient.getApplication();
                    if (app != null && app.getApplicationInfo() != null) {
                        PackageManager pm = app.getPackageManager();
                        if (label == null) {
                            CharSequence loaded = app.getApplicationInfo().loadLabel(pm);
                            if (loaded != null) {
                                label = loaded.toString();
                            }
                        }
                        if (icon == null) {
                            icon = drawableToBitmap(app.getApplicationInfo().loadIcon(pm));
                        }
                    }
                }
                if (label != null || icon != null) {
                    args[1] = new ActivityManager.TaskDescription(label, icon, td.getPrimaryColor());
                }
            }
            return askReal(METHOD, args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.ShouldUpRecreateTask}.
     */
    static final class ShouldUpRecreateTask extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return false;
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetPackageProcessState}.
     */
    static final class GetPackageProcessState extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            // ActivityManager.PROCESS_STATE_FOREGROUND_SERVICE (hidden constant)
            return 4;
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.isUserRunning} (single-user model).
     */
    static final class IsUserRunning extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return true;
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetCurrentUser}.
     */
    static final class GetCurrentUser extends ForwardingHook {
        GetCurrentUser(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            try {
                if (UserInfo.ctor != null) {
                    int flags = UserInfo.FLAG_PRIMARY != null ? UserInfo.FLAG_PRIMARY.get() : 1;
                    return UserInfo.ctor.newInstance(0, "user", flags);
                }
            } catch (Throwable ignored) {
                // 构造不出来就交给真实服务：把一个 null 的 UserInfo 交给访客只会让它在
                // UserHandle 相关路径上 NPE，比多问一次真实服务糟得多。
            }
            return askReal("getCurrentUser", args);
        }
    }

    // ---------------------------------------------------------------- 参数定位小工具

    /**
     * Ported from VirtualBox {@code am/MethodProxies.GetPackageForToken}.
     */
    static final class GetPackageForToken extends ForwardingHook {
        GetPackageForToken(String service) {
            super(service);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof IBinder) {
                String pkg = BActivityManager.get().getPackageForToken((IBinder) args[0]);
                if (pkg != null) {
                    return pkg;
                }
            }
            return askReal("getPackageForToken", args);
        }
    }

    /**
     * Ported from VirtualBox {@code am/MethodProxies.StartNextMatchingActivity} (blocked).
     */
    static final class StartNextMatchingActivity extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return false;
        }
    }
}
