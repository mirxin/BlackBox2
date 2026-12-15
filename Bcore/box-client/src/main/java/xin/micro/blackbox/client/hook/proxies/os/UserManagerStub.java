package xin.micro.blackbox.client.hook.proxies.os;

import android.os.Bundle;
import android.util.Log;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code android.os.IUserManager}（{@code ServiceManager} 名 {@code user}）的 hook，
 * 走 native binder 拦截。
 *
 * <p>对访客隐藏真实的用户档案与限制，并把「按包名作用」的用户查询改写成宿主包名。
 * 单用户模型照搬 VirtualBox：访客永远只看到 {@code (0, "Admin", FLAG_PRIMARY)} 这一个用户，
 * 创建档案 / 删除限制一律当空操作。</p>
 *
 * <h3>与旧实现的差异</h3>
 * <ul>
 *   <li>不再继承 {@code BinderInvocationStub}，不再 {@code replaceSystemService}。</li>
 *   <li>旧实现「改 {@code args} 后 {@code method.invoke}」在新模型下无效（native 转发用的是
 *       调用方的原始 {@code Parcel}），改成「改写 → 自己问一次真实服务 → 交回答案」，
 *       靠 {@code binder_hook.c} 的同接口重入闸门避免递归。</li>
 *   <li>{@code UserInfo} 不再走 {@code mirror.android.content.pm.UserInfo.ctor}（那个 mirror
 *       已经不在本仓库里），改成反射私有构造器 {@code UserInfo(int, String, int)}。</li>
 * </ul>
 *
 * <h3>为什么截断值按<b>声明返回类型</b>现算</h3>
 * <p>{@code IUserManager} 的方法名与返回类型在版本间改过好几轮（例如
 * {@code createUser} 在 Android 16 上已被 {@code createUserWithThrow} 取代，返回类型也从
 * {@code null} 变成了 {@code UserInfo}）。写死一个方法名或一个值，都会在另一版 ROM 上
 * 要么登记不到、要么被客户端强转失败。所以：方法名覆盖新旧两套，值按注册期反射到的
 * {@link Method} 声明类型构造。</p>
 */
public final class UserManagerStub {

    private static final String TAG = "UserManagerStub";

    /** AIDL 的 {@code DESCRIPTOR}，见 {@code android/os/IUserManager.aidl}。 */
    private static final String DESCRIPTOR = "android.os.IUserManager";
    /** {@code Context.USER_SERVICE}。 */
    private static final String SERVICE = "user";

    private UserManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; user hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();

            // --- 按包名作用的限制查询 / 设置：换成宿主包名后问真实服务 ---
            for (String name : new String[]{
                    "setApplicationRestrictions",
                    "getApplicationRestrictions",
                    "getApplicationRestrictionsForUser"}) {
                put(hooks, interfaceClass, name, new ReplaceFirstPkgHook(name));
            }

            // --- 固定结果：单用户模型 / 没有额外档案与限制 ---
            put(hooks, interfaceClass, "getUserInfo", new FixedHook(Kind.SINGLE_USER));
            put(hooks, interfaceClass, "getUsers", new FixedHook(Kind.SINGLE_USER_LIST));
            put(hooks, interfaceClass, "getProfiles", new FixedHook(Kind.EMPTY_LIST));
            put(hooks, interfaceClass, "getUserRestrictions", new FixedHook(Kind.EMPTY_BUNDLE));

            // --- 一律截断成「没有 / 什么都不做」的查询与写入 ---
            //
            // 每一组都同时列出「旧版 AIDL 名字」与「新版 AIDL 名字」：不同 Android 版本 / ROM
            // 上只有其中一套存在，{@link #put} 会按运行期探测自动跳过不存在的那几个。
            for (String name : new String[]{
                    // 档案与用户链：真实服务的 checkCallerIsSystem 只有 system 能调。
                    "getProfileParent",
                    "getUserIcon",
                    "getDefaultGuestRestrictions",
                    // 创建 / 删除用户：绝不能落到真实服务（会在系统里真的多出一个用户）。
                    "createUser",
                    "createUserWithThrow",
                    "createProfileForUser",
                    "createProfileForUserWithThrow",
                    "createProfileForUserEvenWhenDisallowedWithThrow",
                    "removeUser",
                    "removeUserEvenWhenDisallowed",
                    "removeUserOrSetEphemeral",
                    "removeRestrictions",
                    "setDefaultGuestRestrictions",
                    "markGuestForDeletion"}) {
                final Method method = find(interfaceClass, name);
                if (method == null) {
                    Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
                    continue;
                }
                hooks.put(name, new TruncatedHook(method));
            }

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register user hooks", t);
        }
    }

    /** 只在接口确实声明了该方法时登记（版本间方法名有增删）。 */
    private static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                            String name, BinderMethodHook hook) {
        if (find(interfaceClass, name) == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    private static Method find(Class<?> interfaceClass, String name) {
        for (Method method : interfaceClass.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    // ---------------------------------------------------------------- hook 实现

    /** {@link FixedHook} 支持的几种结果形态（按是哪个方法决定的）。 */
    private enum Kind {
        /** {@code UserInfo getUserInfo(int)}。 */
        SINGLE_USER,
        /** {@code List<UserInfo> getUsers(...)}。 */
        SINGLE_USER_LIST,
        /** {@code List<...> getProfiles(...)}：空列表。 */
        EMPTY_LIST,
        /** {@code Bundle getUserRestrictions(int)}：空 Bundle。 */
        EMPTY_BUNDLE
    }

    /** 固定结果 hook：值在注册期算好。 */
    static final class FixedHook extends BinderMethodHook {
        private final Object result;

        FixedHook(Kind kind) {
            this.result = valueOf(kind);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        private static Object valueOf(Kind kind) {
            switch (kind) {
                case SINGLE_USER:
                    return singleUser();
                case SINGLE_USER_LIST:
                    return Collections.singletonList(singleUser());
                case EMPTY_BUNDLE:
                    return new Bundle();
                case EMPTY_LIST:
                default:
                    return Collections.emptyList();
            }
        }
    }

    /**
     * 按被 hook 方法的<b>声明返回类型</b>给一个「没有 / 已当成功」的截断值。
     *
     * <p>返回类型在注册期从 {@link Method} 上读定，之后每次调用只读不写。{@code void} 与引用
     * 类型都必须声明 {@link #returnsNullResult()}：否则 {@code dispatch} 会把 null 判成
     * 「不拦截」，把事务转发出去 —— 对「创建用户 / 删除用户」这类方法，转发就意味着真的在
     * 系统里创建 / 删除一个用户。</p>
     */
    static final class TruncatedHook extends BinderMethodHook {
        private final Object value;

        TruncatedHook(Method method) {
            this.value = defaultValue(method.getReturnType());
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return value;
        }

        @Override
        protected boolean returnsNullResult() {
            // void 与「正确答案就是 null」的引用类型都靠这一句截断；boolean / int 的
            // null 也会被 dispatch 按声明类型写成 false / 0，语义是「没成功 / 没有」。
            return true;
        }

        private static Object defaultValue(Class<?> type) {
            if (type == boolean.class) {
                return Boolean.FALSE;
            }
            if (type == int.class) {
                return 0;
            }
            if (type == long.class) {
                return 0L;
            }
            // void / UserInfo / Bundle / List / ParceledListSlice：null 就是「没有」。
            return null;
        }
    }

    /** 把第一个装着的包名换成宿主包名，再问真实服务。 */
    static final class ReplaceFirstPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceFirstPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // setApplicationRestrictions 返回 void；两个 get* 返回 Bundle，而「没有限制」的
            // 正确答案就是 null。真实调用被 callQuietly 吞成 null 时也不能退化成
            // 「转发访客包名」—— 那会抛 SecurityException 把访客打死。
            return true;
        }
    }

    // ---------------------------------------------------------------- UserInfo

    /** {@code android.content.pm.UserInfo} 的 {@code (int id, String name, int flags)} 构造器。 */
    private static volatile Constructor<?> userInfoCtor;
    private static volatile int flagPrimary = -1;

    /**
     * 造一个 {@code UserInfo(0, "Admin", FLAG_PRIMARY)}。
     *
     * <p>构造器是私有的（framework 内部用），必须 {@code setAccessible(true)}；
     * {@code FLAG_PRIMARY} 是 {@code @hide} 常量，拿字段失败时退回 AOSP 的字面量 1。</p>
     */
    private static Object singleUser() {
        try {
            if (userInfoCtor == null) {
                Class<?> type = Class.forName("android.content.pm.UserInfo");
                Constructor<?> ctor = type.getDeclaredConstructor(
                        int.class, String.class, int.class);
                ctor.setAccessible(true);
                userInfoCtor = ctor;
            }
            return userInfoCtor.newInstance(0, "Admin", primaryFlag());
        } catch (Throwable t) {
            Log.w(TAG, "unable to build UserInfo", t);
            return null;
        }
    }

    /** {@code UserInfo.FLAG_PRIMARY}。 */
    private static int primaryFlag() {
        int cached = flagPrimary;
        if (cached >= 0) {
            return cached;
        }
        int value = 1;
        try {
            Field field = Class.forName("android.content.pm.UserInfo").getField("FLAG_PRIMARY");
            value = field.getInt(null);
        } catch (Throwable ignored) {
            // @hide 常量在部分 ROM 上被内联掉：字面量 1 就是 AOSP 的值。
        }
        flagPrimary = value;
        return value;
    }
}
