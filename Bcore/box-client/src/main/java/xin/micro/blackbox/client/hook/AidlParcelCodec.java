package xin.micro.blackbox.client.hook;

import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.text.TextUtils;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.ParameterizedType;
import java.lang.reflect.Type;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * AIDL {@link Parcel} 编解码器（供 {@link NativeBinderRegistry} 使用）。
 *
 * <p>历史上几套 binder 级 hook 各写了一份「按参数类型读 Parcel / 按运行时类型写结果」的代码，
 * 两套都已经随动态代理体系删除（现在只剩 native binder 拦截这一条路）。它们暴露出的缺陷是
 * 本类要解决的：</p>
 *
 * <ul>
 *   <li>Parcelable 参数（{@code ComponentName} / {@code Intent} / {@code VersionedPackage}）
 *       被直接交给 {@code CREATOR.createFromParcel()} 读，<b>没有跳过 AIDL 的 presence int</b>。
 *       读到的位置整体前移 4 字节，末尾校验必然失败 → {@code getActivityInfo} /
 *       {@code getServiceInfo} / {@code getReceiverInfo} / {@code getProviderInfo} 这几个
 *       「虚拟包内的组件查询」hook 长期静默失效（虚拟应用查不到自己的组件）。</li>
 *   <li>参数类型没覆盖 {@code IBinder} / {@code IInterface} / 泛型 {@code List} / 数组，
 *       遇到就返回 null 整条 hook 放弃。</li>
 *   <li>结果按 <b>运行时类型</b> 回写，而 binder 侧只认 <b>方法声明类型</b>：声明
 *       {@code void} 的方法被写入一个多余的 int；声明 {@code List<String>} 的方法被写成
 *       「presence + ParceledListSlice」，客户端按 {@code writeStringList} 的格式去读就错位。</li>
 * </ul>
 *
 * <p>本类把这两件事收拢成一份实现，并且：</p>
 *
 * <ol>
 *   <li><b>按方法声明编解码</b>：结果按 {@code method.getReturnType()} / 泛型返回类型写，
 *       参数按 {@code method.getParameterTypes()} 读。</li>
 *   <li><b>编码变体自协商</b>：AIDL 对 {@code Bundle}（{@code writeBundle} 长度前缀 vs
 *       {@code writeTypedObject} presence+Bundle）、对 Parcelable 是否带 presence 位，在不同
 *       生成器/手写 Parcel 之间并不统一。这里按「解析完必须正好读到 dataSize」校验几种组合，
 *       命中后把变体号缓存在方法上，后续调用只走命中的那一种（热路径无额外开销）。</li>
 *   <li><b>热路径零反射</b>：{@code CREATOR}、接口的 {@code $Stub.asInterface}、泛型 List 的
 *       元素类型全部在方法级 {@link MethodInfo} 里缓存，一次 binder 事务里只剩 Parcel 读写。</li>
 * </ol>
 *
 * <p>编解码失败一律返回 {@code null} 交给调用方「退化成纯转发」：少一个 hook 可以接受，
 * 把参数读错或把结果写错格式绝不可以。</p>
 */
@SuppressWarnings("deprecation") // Parcel#readArrayList/readArray 是 AIDL 线上格式，无替代品
public final class AidlParcelCodec {

    private static final String TAG = "AidlParcelCodec";

    /**
     * Parcelable 是否带 presence int（AIDL {@code writeTypedObject} 语义）。
     */
    private static final int VARIANT_PARCELABLE_PRESENCE = 1;
    /**
     * {@code Bundle} 是否按 {@code writeTypedObject} 编码（带 presence），否则按 {@code writeBundle}。
     */
    private static final int VARIANT_BUNDLE_TYPED = 1 << 1;

    /**
     * {@code AttributionSource} 的类名。
     *
     * <p>Android 12+ 把它用作「调用者身份」参数（取代裸包名 + uid），在 {@code IContentProvider}、
     * {@code IPackageManager}、{@code INotificationManager} 等一大批接口上都有。它是 @hide
     * （{@code android.jar} 里看不到），所以只能按名字判断、按反射读。</p>
     */
    private static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";

    /**
     * AIDL 生成代码在回复事务里写任何 {@code Parcelable}（返回值 / {@code out} 参数 /
     * {@code Parcelable[]} / {@code List<Parcelable>}）时一律带的 contextual flag。
     *
     * <p>它不只影响编码（线上格式完全相同），部分类型的 {@code writeToParcel} 会看它做
     * 收尾动作：{@code InputChannel} / {@code SurfaceControl} 在带 flag 时调用
     * {@code dispose()} 释放 native 资源。传 0 会留下 native 泄漏，必须照抄。</p>
     */
    private static final int RETURN_VALUE = Parcelable.PARCELABLE_WRITE_RETURN_VALUE;

    /**
     * 变体尝试顺序：先试「最标准」的 modern AIDL 编码（Parcelable 带 presence、Bundle 按
     * writeTypedObject 编码）。
     * 命中后会写回 {@link MethodInfo#variant}，后续调用直接命中。
     */
    private static final int[] VARIANTS = {
            VARIANT_PARCELABLE_PRESENCE | VARIANT_BUNDLE_TYPED,
            VARIANT_PARCELABLE_PRESENCE,
            VARIANT_BUNDLE_TYPED,
            0,
    };

    private static final Map<Method, MethodInfo> methods = new ConcurrentHashMap<>();

    private AidlParcelCodec() {
    }

    // ---------------------------------------------------------------- 解码

    /**
     * 从 {@code data} 当前指针位置读出 {@code method} 的全部参数（带<b>参数方向</b>）。
     *
     * <p>调用方必须已经把指针移到「接口描述符之后、第一个参数之前」（注：native 侧已经算好
     * {@code argsOffset} 并通过 {@code NativeBinderRegistry.Interface.dispatch} 的
     * {@code data.setDataPosition(argsOffset)} 定位；本类不再自己跳信封）。成功时指针停在
     * {@code dataSize()}；失败（任何变体都对不上）时指针还原到进入时的位置并返回
     * {@code null}。</p>
     *
     * <p>AIDL 里 {@code out} 参数<b>不在 data 里</b> —— 生成代码在 Stub 侧直接
     * {@code new Xxx()} 造一个空对象再交给实现填充。按「全部是 in」去读，指针会从错位处
     * 继续往下，末尾校验必然失败，整条 hook 静默退化成转发。少数带 {@code out} 的接口
     * （{@code IWallpaperManager.getWallpaper} 的 {@code out Bundle}、
     * {@code ILocationManager.sendExtraCommand} 的 {@code inout Bundle}、
     * {@code IWindowSession.relayout} 的 {@code out Rect} …）必须把方向告诉本类。</p>
     *
     * <p>{@code inout} 与 {@code in} 在线格式上<b>没有区别</b>，都是正常编码；区别只体现在
     * reply 里（{@code inout} 要写回去）。{@code out} 数组例外：客户端必须先在 data 里写一个
     * 长度，服务端据此分配缓冲区，所以这里要读掉那个 int。</p>
     *
     * <p>方向表长度必须与方法实际参数个数一致；不一致说明平台改了 AIDL 签名而登记处没跟上，
     * 这里直接返回 {@code null} 放弃解码（交给 native 原样转发），不会退化成「全部 in」。</p>
     *
     * @param directions 每个参数的方向，下标与方法参数一一对应；{@code null} 表示全部是 in
     */
    public static Object[] decodeArgs(Parcel data, Method method, int[] directions) {
        if (data == null || method == null) {
            return null;
        }
        MethodInfo info = infoOf(method);
        final int[] dirs;
        if (directions == null) {
            dirs = null;
        } else if (directions.length != info.rawTypes.length) {
            // 登记的方向表和当前平台实际的 AIDL 方法签名对不上（系统升级改过签名、或登记处写错）。
            // 绝不能退化成「全部 IN」：OUT 参数会被当成 IN 去读，Parcel 越界读返回 0 且不推进
            // 指针，末尾校验会被误判成功，hook 拿着一组 null 的 out 参数去代问真实服务，
            // 真实事务已经开始执行（有副作用）之后才失败 —— 再退回转发就是重复执行一次。
            Log.w(TAG, "direction table length " + directions.length + " != "
                    + info.rawTypes.length + " for " + method.getName()
                    + ", fallback to forward");
            return null;
        } else {
            dirs = directions;
        }
        final int end = data.dataSize();
        final int start = data.dataPosition();

        int preferred = info.variant;
        if (preferred >= 0) {
            Object[] args = tryDecode(data, info, preferred, end, dirs);
            if (args != null) {
                return args;
            }
            // 缓存过的变体失效（换了个调用方 / 手写 Parcel），退回全量尝试。
            info.variant = -1;
        }
        for (int variant : VARIANTS) {
            if (variant == preferred) {
                continue;
            }
            data.setDataPosition(start);
            Object[] args = tryDecode(data, info, variant, end, dirs);
            if (args != null) {
                info.variant = variant;
                return args;
            }
        }
        data.setDataPosition(start);
        Log.w(TAG, "cannot decode args of " + method.getName() + ", fallback to forward");
        return null;
    }

    /**
     * 参数方向：正常参与编解码，且在 reply 里写回。
     */
    public static final int DIR_IN = 0;
    /**
     * 参数方向：不在 data 里，Stub 侧自己造空对象；在 reply 里写回。
     */
    public static final int DIR_OUT = 1;
    /**
     * 参数方向：在 data 里，且要在 reply 里写回。
     */
    public static final int DIR_INOUT = 2;

    private static Object[] tryDecode(Parcel data, MethodInfo info, int variant, int end,
                                      int[] directions) {
        final int start = data.dataPosition();
        try {
            Object[] args = new Object[info.rawTypes.length];
            for (int i = 0; i < args.length; i++) {
                final int direction = directions == null ? DIR_IN : directions[i];
                final int before = data.dataPosition();
                final Object value = readValue(data, info.genericTypes[i], info.rawTypes[i],
                        variant, info, direction);
                final int after = data.dataPosition();
                if (direction == DIR_OUT && !info.rawTypes[i].isArray()) {
                    // 非数组 out 参数不占用 data（Stub 侧自己 new 空对象）。
                    if (after != before) {
                        throw new IllegalArgumentException("out param consumed data");
                    }
                } else if (after <= before) {
                    // IN / INOUT / out 数组（要读长度 int）都必然至少消耗 4 字节。
                    // 没有消耗 = Parcel 已经越界读了，readInt 在越界时返回 0 且不推进指针，
                    // 不在这里拦下来就会被后面的「读到末尾」校验误判成功。
                    throw new IllegalArgumentException("param consumed no data");
                }
                args[i] = value;
            }
            if (data.dataPosition() == end) {
                return args;
            }
            // 没读到末尾：可能是尾部还有 AIDL 未声明的东西，也可能读错位置。
            // 严格判定，宁可退化成转发。
        } catch (Throwable t) {
            // 换一个变体再试
        }
        data.setDataPosition(start);
        return null;
    }

    private static Object readValue(Parcel data, Type genericType, Class<?> rawType,
                                    int variant, MethodInfo info, int direction)
            throws Exception {
        if (direction == DIR_OUT) {
            // out 参数不在 data 里：给 hook 一个可写的空对象即可。数组例外 —— 客户端在
            // data 里写了自己的长度，服务端据此分配（见 AIDL 生成代码的 _argN_length）。
            if (rawType.isArray()) {
                return readOutArray(data, rawType.getComponentType());
            }
            return emptyOutValue(rawType);
        }
        if (rawType == int.class || rawType == Integer.class) {
            return data.readInt();
        }
        if (rawType == long.class || rawType == Long.class) {
            return data.readLong();
        }
        if (rawType == boolean.class || rawType == Boolean.class) {
            return data.readInt() != 0;
        }
        if (rawType == float.class || rawType == Float.class) {
            return data.readFloat();
        }
        if (rawType == double.class || rawType == Double.class) {
            return data.readDouble();
        }
        if (rawType == byte.class || rawType == Byte.class) {
            return (byte) data.readInt();
        }
        if (rawType == char.class || rawType == Character.class) {
            return (char) data.readInt();
        }
        if (rawType == short.class || rawType == Short.class) {
            return (short) data.readInt();
        }
        if (rawType == String.class) {
            return data.readString();
        }
        if (rawType == CharSequence.class) {
            // AIDL 生成代码：write 为先写 presence int（null 写 0），非 null 写 1 再
            // TextUtils.writeToParcel；read 是 readTypedObject(CHAR_SEQUENCE_CREATOR)。
            // **不是** writeString —— TextUtils 的格式里还有 kind int / span 列表，
            // 按 String 读会让指针错位（enqueueTextToast / showBootMessage /
            // setHarmfulAppWarning 都带 CharSequence 参数）。
            if (data.readInt() == 0) {
                return null;
            }
            return TextUtils.CHAR_SEQUENCE_CREATOR.createFromParcel(data);
        }
        if (rawType == IBinder.class) {
            return data.readStrongBinder();
        }
        if (rawType == Bundle.class) {
            ClassLoader loader = AidlParcelCodec.class.getClassLoader();
            if ((variant & VARIANT_BUNDLE_TYPED) != 0) {
                return data.readInt() != 0 ? data.readBundle(loader) : null;
            }
            return data.readBundle(loader);
        }
        if (rawType == Object.class) {
            return data.readValue(AidlParcelCodec.class.getClassLoader());
        }
        if (List.class.isAssignableFrom(rawType)) {
            return readList(data, genericType, info);
        }
        if (Map.class.isAssignableFrom(rawType)) {
            return readMap(data, genericType, variant, info);
        }
        if (rawType.isArray()) {
            return readArray(data, rawType.getComponentType());
        }
        if (ATTRIBUTION_SOURCE.equals(rawType.getName())) {
            // 只有 Android 12+ 有；不能编译期引用（@hide），走反射。
            return readAttributionSource(data, variant, info);
        }
        if (Parcelable.class.isAssignableFrom(rawType)) {
            Parcelable.Creator<?> creator = info.creatorOf(rawType);
            if ((variant & VARIANT_PARCELABLE_PRESENCE) != 0) {
                return data.readInt() != 0 ? creator.createFromParcel(data) : null;
            }
            return creator.createFromParcel(data);
        }
        if (rawType.isInterface()) {
            // AIDL 接口参数一律以 binder 传入，进程内用 $Stub.asInterface 还原成 dex 定义的代理。
            IBinder binder = data.readStrongBinder();
            return binder == null ? null : info.asInterfaceOf(rawType, binder);
        }
        throw new IllegalArgumentException("unsupported parameter type: " + rawType.getName());
    }

    /**
     * {@code out} 数组：客户端写了一个长度 int，服务端据此分配缓冲区。
     *
     * <p>长度校验照抄 AIDL 生成代码（上限 1M，负数表示 null），不做「更宽松」的解读 ——
     * 这条路径上少读一个 int 就会让后面所有参数错位。</p>
     */
    private static Object readOutArray(Parcel data, Class<?> component) {
        final int length = data.readInt();
        if (length > 1000000) {
            throw new IllegalArgumentException("out array too large: " + length);
        }
        if (length < 0) {
            return null;
        }
        if (component == int.class || component == Integer.class) {
            return new int[length];
        }
        if (component == long.class || component == Long.class) {
            return new long[length];
        }
        if (component == byte.class || component == Byte.class) {
            return new byte[length];
        }
        if (component == boolean.class || component == Boolean.class) {
            return new boolean[length];
        }
        if (component == char.class || component == Character.class) {
            return new char[length];
        }
        if (component == float.class || component == Float.class) {
            return new float[length];
        }
        if (component == double.class || component == Double.class) {
            return new double[length];
        }
        if (component == String.class || component == CharSequence.class) {
            return new String[length];
        }
        if (!component.isPrimitive()) {
            return java.lang.reflect.Array.newInstance(component, length);
        }
        throw new IllegalArgumentException("unsupported out array: " + component.getName());
    }

    /**
     * {@code out} 非数组参数：Stub 侧造空对象交给实现填充。
     *
     * <p>只覆盖 AIDL 允许作 out 的类型（引用类型：Parcelable / Bundle / 接口 / List / Map）。
     * 原始类型和 String 在 AIDL 里不能声明 out，真遇到说明方向表写错了 —— 抛出去让
     * {@code tryDecode} 换变体，最终退化成纯转发。</p>
     */
    private static Object emptyOutValue(Class<?> rawType) {
        if (rawType == Bundle.class) {
            return new Bundle();
        }
        if (rawType == IBinder.class || rawType.isInterface()) {
            // out 的 binder / 接口参数按 null 传：AIDL 里这类 out 的语义就是「服务端回填」。
            return null;
        }
        if (List.class.isAssignableFrom(rawType)) {
            return new ArrayList<>();
        }
        if (Map.class.isAssignableFrom(rawType)) {
            return new HashMap<>();
        }
        if (Parcelable.class.isAssignableFrom(rawType)) {
            try {
                // Parcelable 的公开约定：有一个无参构造器就能 new。AIDL 的 out Parcelable
                // （Point / Rect / InsetsState …）都满足。
                return rawType.getDeclaredConstructor().newInstance();
            } catch (Throwable t) {
                throw new IllegalArgumentException(
                        "cannot instantiate out parameter " + rawType.getName(), t);
            }
        }
        throw new IllegalArgumentException("unsupported out parameter: " + rawType.getName());
    }

    private static Object readList(Parcel data, Type genericType, MethodInfo info) throws Exception {
        Type element = elementTypeOf(genericType);
        if (element == String.class) {
            return data.createStringArrayList();
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            return data.createTypedArrayList(info.creatorOf((Class<?>) element));
        }
        return data.readArrayList(AidlParcelCodec.class.getClassLoader());
    }

    /**
     * 读 AIDL 的 {@code Map<K,V>} 参数。
     *
     * <p>线上格式与 {@code Parcel#readHashMap} <b>不同</b>：AIDL 生成代码对泛型 Map 写的是
     * 「长度 int（null 为 -1）+ 逐项 {@code writeString(key)} + {@code WriteToParcelFor(value)}」，
     * 即 value 按<b>它自己的声明类型</b>编码（String 就是 writeString，Parcelable 是
     * writeTypedObject …），没有 {@code writeValue} 的类型 tag。{@code notifyDexLoad} 的
     * {@code Map<String,String> classLoaderContextMap} 就因此一直解不出来
     * （codec 按 readHashMap 解，类型 tag 不匹配 → 每次 fallback to forward）。</p>
     *
     * <p>只有裸 {@code Map}（解析不出泛型实参）才走 {@code readHashMap}，与生成代码的
     * {@code else} 分支一致。</p>
     */
    private static Object readMap(Parcel data, Type genericType, int variant, MethodInfo info)
            throws Exception {
        final Type valueType = mapValueTypeOf(genericType);
        if (valueType == null) {
            return data.readHashMap(AidlParcelCodec.class.getClassLoader());
        }
        final int size = data.readInt();
        if (size < 0) {
            // AIDL 生成代码：N < 0 → null（-1 表示 null map）。
            return null;
        }
        if (size > 1000000) {
            throw new IllegalArgumentException("map too large: " + size);
        }
        final Class<?> valueRaw = rawOf(valueType);
        if (valueRaw == null) {
            // 泛型实参是通配符 / 类型变量（AIDL 不会生成）：读法不确定，宁可退化成转发。
            throw new IllegalArgumentException("unsupported map value type " + valueType);
        }
        final Map<Object, Object> map = new HashMap<>();
        for (int i = 0; i < size; i++) {
            final String key = data.readString();
            final Object value = readValue(data, valueType, valueRaw, variant, info, DIR_IN);
            map.put(key, value);
        }
        return map;
    }

    private static Object readArray(Parcel data, Class<?> component) {
        if (component == String.class) {
            return data.createStringArray();
        }
        if (component == int.class || component == Integer.class) {
            return data.createIntArray();
        }
        if (component == long.class || component == Long.class) {
            return data.createLongArray();
        }
        if (component == byte.class || component == Byte.class) {
            return data.createByteArray();
        }
        if (component == boolean.class || component == Boolean.class) {
            return data.createBooleanArray();
        }
        if (component == char.class || component == Character.class) {
            return data.createCharArray();
        }
        if (component == float.class || component == Float.class) {
            return data.createFloatArray();
        }
        if (component == double.class || component == Double.class) {
            return data.createDoubleArray();
        }
        if (Parcelable.class.isAssignableFrom(component)) {
            Parcelable.Creator<?> creator = creatorOf(component);
            if (creator != null) {
                return data.createTypedArray(creator);
            }
        }
        // 兜底：AIDL 的 readArray 对其它类型也走 Object[]（数组长度 + 逐项 readValue）。
        return data.readArray(AidlParcelCodec.class.getClassLoader());
    }

    // ---------------------------------------------------------------- 编码结果

    /**
     * 写返回值 + {@code out}/{@code inout} 参数。
     *
     * <p>AIDL 生成代码的顺序是<b>先写返回值，再依次写 out/inout 参数</b>（见任意
     * {@code $Stub} 的 {@code case TRANSACTION_*} 分支）。写错顺序、或漏写一个 out 参数，
     * 客户端从 reply 里读到的就是垃圾 —— 比不拦这条事务还糟。</p>
     *
     * <p>写 out 参数的编码与「写返回值」不同：Parcelable 一律按
     * {@code _Parcel.writeTypedObject(reply, arg, PARCELABLE_WRITE_RETURN_VALUE)}（带 presence
     * int），数组按 {@code writeXxxArray}（自带长度）。{@code Bundle} 也走 presence 形式。</p>
     *
     * <p>{@code reply} 必须先由调用方 {@code writeNoException()}；{@code void} 方法这里不写
     * 返回值。</p>
     *
     * @param directions 每个参数的方向（{@code null} 表示全部 in，即没有 out 参数）
     * @param args       解码出来（并被 hook 就地改过）的实参
     */
    public static void writeResult(Parcel reply, Method method, Object result,
                                   int[] directions, Object[] args) throws Exception {
        if (reply == null || method == null) {
            return;
        }
        Class<?> type = method.getReturnType();
        if (type != void.class) {
            writeReturnValue(reply, method, type, result);
        }
        if (directions == null || args == null) {
            return;
        }
        final int count = Math.min(directions.length, args.length);
        for (int i = 0; i < count; i++) {
            if (directions[i] == DIR_IN) {
                continue;
            }
            writeOutArg(reply, method.getParameterTypes()[i],
                    method.getGenericParameterTypes()[i], args[i]);
        }
    }

    /**
     * 写返回值本身。
     *
     * <p>要带着 {@code method} 进来（而不只是 {@code type}）：声明为 {@code List<T>} 的返回值
     * 必须按<b>泛型</b>返回类型选编码（{@code writeStringList} / {@code writeTypedList} /
     * {@code writeList}），只看擦除后的 {@code List} 是选不出来的。</p>
     */
    private static void writeReturnValue(Parcel reply, Method method, Class<?> type, Object result)
            throws Exception {
        if (type == boolean.class || type == Boolean.class) {
            reply.writeInt(asBoolean(result) ? 1 : 0);
            return;
        }
        if (type == int.class || type == Integer.class) {
            reply.writeInt(asInt(result));
            return;
        }
        if (type == long.class || type == Long.class) {
            reply.writeLong(asLong(result));
            return;
        }
        if (type == float.class || type == Float.class) {
            reply.writeFloat(result instanceof Number ? ((Number) result).floatValue() : 0f);
            return;
        }
        if (type == double.class || type == Double.class) {
            reply.writeDouble(result instanceof Number ? ((Number) result).doubleValue() : 0d);
            return;
        }
        if (type == byte.class || type == Byte.class) {
            reply.writeInt(result instanceof Number ? ((Number) result).byteValue() : 0);
            return;
        }
        if (type == short.class || type == Short.class) {
            reply.writeInt(result instanceof Number ? ((Number) result).shortValue() : 0);
            return;
        }
        if (type == char.class || type == Character.class) {
            reply.writeInt(result instanceof Character ? (Character) result
                    : (result instanceof Number ? ((Number) result).intValue() : 0));
            return;
        }
        if (type == String.class) {
            reply.writeString(result == null ? null : String.valueOf(result));
            return;
        }
        if (type == CharSequence.class) {
            // 与 readValue 的 CharSequence 分支对称：presence int + TextUtils.writeToParcel。
            if (result == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                TextUtils.writeToParcel((CharSequence) result, reply, RETURN_VALUE);
            }
            return;
        }
        if (type == IBinder.class) {
            reply.writeStrongBinder(result instanceof IBinder ? (IBinder) result : null);
            return;
        }
        if (IInterface.class.isAssignableFrom(type)) {
            reply.writeStrongBinder(result instanceof IInterface
                    ? ((IInterface) result).asBinder() : null);
            return;
        }
        if (List.class.isAssignableFrom(type)) {
            writeList(reply, method, result);
            return;
        }
        if (Map.class.isAssignableFrom(type)) {
            writeMap(reply, method.getGenericReturnType(), result, RETURN_VALUE);
            return;
        }
        if (type.isArray()) {
            writeArray(reply, type.getComponentType(), result);
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            writeParcelable(reply, type, result);
            return;
        }
        // 未知类型：保持旧行为，写 readValue 的对称编码。
        reply.writeValue(result);
    }

    /**
     * 写一个 {@code out} / {@code inout} 参数。
     *
     * <p>与 {@link #writeReturnValue} 的区别只在 Parcelable：AIDL 对 out 参数用
     * {@code writeTypedObject}（带 presence）而不是裸 {@code writeToParcel}。Bundle 也是
     * 带 presence 的形式（因为 {@code Bundle} 自己就是 Parcelable）。</p>
     */
    private static void writeOutArg(Parcel reply, Class<?> type, Type genericType, Object value) {
        if (type.isArray()) {
            // 数组自带长度，与「写返回值」的编码一致。
            writeArray(reply, type.getComponentType(), value);
            return;
        }
        // out/inout 参数的 AIDL 生成代码一律传 PARCELABLE_WRITE_RETURN_VALUE，这里必须照抄：
        // 某些 Parcelable（InputChannel / SurfaceControl / ParcelFileDescriptor）的
        // writeToParcel 会看这个 flag 做 dispose()/releaseResources()，传 0 会留下 native 泄漏。
        final int flags = RETURN_VALUE;
        if (type == Bundle.class) {
            if (value instanceof Bundle) {
                reply.writeInt(1);
                ((Bundle) value).writeToParcel(reply, flags);
            } else {
                reply.writeInt(0);
            }
            return;
        }
        if (type == CharSequence.class) {
            if (value == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                TextUtils.writeToParcel((CharSequence) value, reply, flags);
            }
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            if (value == null) {
                reply.writeInt(0);
                return;
            }
            final Parcelable parcelable = coerceParcelable(type, value);
            if (parcelable == null) {
                // 运行时类型与声明类型不符时不能硬写：客户端会按声明的 CREATOR 去读
                // writeToParcel 的内容，读到的是另一套字段布局 —— 轻则 null，重则
                // 在 readParcelableCreator / readFromParcel 里 NPE。
                throw new IllegalArgumentException("out arg type mismatch: declared "
                        + type.getName() + ", actual " + value.getClass().getName());
            }
            reply.writeInt(1);
            parcelable.writeToParcel(reply, flags);
            return;
        }
        if (type == IBinder.class) {
            reply.writeStrongBinder(value instanceof IBinder ? (IBinder) value : null);
            return;
        }
        if (List.class.isAssignableFrom(type)) {
            writeListUntyped(reply, genericType, value, flags);
            return;
        }
        if (Map.class.isAssignableFrom(type)) {
            writeMap(reply, genericType, value, flags);
            return;
        }
        // AIDL 只允许引用类型作 out；走到这里说明方向表写错了，写个 null 保平。
        Log.w(TAG, "cannot write out arg of type " + type.getName());
        reply.writeValue(null);
    }

    @SuppressWarnings("unchecked")
    private static void writeList(Parcel reply, Method method, Object result) {
        List<?> list = toList(result);
        Type element = elementTypeOf(method.getGenericReturnType());
        if (element == String.class) {
            reply.writeStringList((List<String>) list);
            return;
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            // 与 AIDL 生成代码一致：writeTypedList 带 PARCELABLE_WRITE_RETURN_VALUE。
            // 公开的 Parcel#writeTypedList(List) 只传 0，所以这里自己按线上格式写
            // （长度 int + 逐项 writeTypedObject），才能把 flag 带到 writeToParcel。
            writeTypedList(reply, (List<? extends Parcelable>) list, RETURN_VALUE);
            return;
        }
        // 声明是裸 List（或解析不出元素类型）：AIDL 用 writeList，逐项 writeValue。
        reply.writeList(list);
    }

    private static List<?> toList(Object result) {
        if (result instanceof List) {
            return (List<?>) result;
        }
        if (ParceledListSliceCompat.isParceledListSlice(result)) {
            List<?> unwrapped = ParceledListSliceCompat.getList(result);
            if (unwrapped != null) {
                return unwrapped;
            }
        }
        return new ArrayList<>();
    }

    /**
     * 写 AIDL 的 {@code Map<K,V>} 返回值 / {@code out} 参数（与 {@link #readMap} 对称）。
     *
     * <p>泛型 Map：{@code writeInt(size)}（null 写 -1）+ 逐项 {@code writeString(key)} +
     * value 按声明类型编码（{@link #writeValue}），<b>不能</b>用 {@code Parcel#writeMap} ——
     * 后者会插类型 tag，客户端按 AIDL 的 {@code readInt + readString + 按类型读} 解必然错位。
     * 裸 Map 才退回 {@code writeMap}（与生成代码的 {@code else} 分支一致）。</p>
     *
     * <p>value 的运行时类型必须与声明的泛型实参兼容：客户端按声明类型去读，类型不符会读坏
     * （与 {@link #writeParcelable} 同一个理由）。</p>
     */
    private static void writeMap(Parcel reply, Type genericType, Object value, int flags) {
        final Type valueType = mapValueTypeOf(genericType);
        if (valueType == null) {
            reply.writeMap((Map) value);
            return;
        }
        if (value == null) {
            reply.writeInt(-1);
            return;
        }
        if (!(value instanceof Map)) {
            throw new IllegalArgumentException("map type mismatch: actual "
                    + value.getClass().getName());
        }
        final Class<?> valueRaw = rawOf(valueType);
        if (valueRaw == null) {
            throw new IllegalArgumentException("unsupported map value type " + valueType);
        }
        final Map<?, ?> map = (Map<?, ?>) value;
        reply.writeInt(map.size());
        for (Map.Entry<?, ?> entry : map.entrySet()) {
            final Object key = entry.getKey();
            if (key != null && !(key instanceof String)) {
                throw new IllegalArgumentException("map key must be String: actual "
                        + key.getClass().getName());
            }
            reply.writeString((String) key);
            final Object item = entry.getValue();
            if (item != null && !valueRaw.isInstance(item)) {
                throw new IllegalArgumentException("map value type mismatch: declared "
                        + valueRaw.getName() + ", actual " + item.getClass().getName());
            }
            writeValue(reply, valueType, valueRaw, item, flags);
        }
    }

    /**
     * 按声明的泛型写一个 {@code List<T>}（Map value / out 参数用）：String 走
     * {@code writeStringList}、Parcelable 走 {@code writeTypedList(flags)}、其余 {@code writeList}。
     */
    private static void writeListUntyped(Parcel reply, Type genericType, Object value, int flags) {
        final Type element = elementTypeOf(genericType);
        if (element == String.class) {
            @SuppressWarnings("unchecked")
            List<String> strings = (List<String>) value;
            reply.writeStringList(strings);
            return;
        }
        if (element instanceof Class && Parcelable.class.isAssignableFrom((Class<?>) element)) {
            @SuppressWarnings("unchecked")
            List<? extends Parcelable> items = (List<? extends Parcelable>) value;
            writeTypedList(reply, items, flags);
            return;
        }
        reply.writeList((List<?>) value);
    }

    /**
     * 按声明的泛型类型写一个 Map value / 任意值（供 {@link #writeMap} 与 Map 嵌套使用）。
     * 只覆盖 AIDL Map value 可能出现的类型（String / 原始类型 / Parcelable / IBinder / 接口 /
     * List / Map）；其它类型直接抛，避免写坏 reply。
     */
    private static void writeValue(Parcel reply, Type genericType, Class<?> type, Object value,
                                   int flags) {
        if (type == null) {
            reply.writeValue(value);
            return;
        }
        if (type == String.class) {
            if (value != null && !(value instanceof String)) {
                throw new IllegalArgumentException("map value type mismatch: declared "
                        + String.class.getName() + ", actual " + value.getClass().getName());
            }
            reply.writeString((String) value);
            return;
        }
        if (type == CharSequence.class) {
            if (value == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                TextUtils.writeToParcel((CharSequence) value, reply, flags);
            }
            return;
        }
        if (type == boolean.class || type == Boolean.class) {
            reply.writeInt(asBoolean(value) ? 1 : 0);
            return;
        }
        if (type == int.class || type == Integer.class) {
            reply.writeInt(asInt(value));
            return;
        }
        if (type == long.class || type == Long.class) {
            reply.writeLong(asLong(value));
            return;
        }
        if (type == float.class || type == Float.class) {
            reply.writeFloat(value instanceof Number ? ((Number) value).floatValue() : 0f);
            return;
        }
        if (type == double.class || type == Double.class) {
            reply.writeDouble(value instanceof Number ? ((Number) value).doubleValue() : 0d);
            return;
        }
        if (type == byte.class || type == Byte.class) {
            reply.writeInt(value instanceof Number ? ((Number) value).byteValue() : 0);
            return;
        }
        if (type == short.class || type == Short.class) {
            reply.writeInt(value instanceof Number ? ((Number) value).shortValue() : 0);
            return;
        }
        if (type == char.class || type == Character.class) {
            reply.writeInt(value instanceof Character ? (Character) value
                    : (value instanceof Number ? ((Number) value).intValue() : 0));
            return;
        }
        if (type == IBinder.class) {
            reply.writeStrongBinder(value instanceof IBinder ? (IBinder) value : null);
            return;
        }
        if (IInterface.class.isAssignableFrom(type)) {
            reply.writeStrongBinder(value instanceof IInterface
                    ? ((IInterface) value).asBinder() : null);
            return;
        }
        if (List.class.isAssignableFrom(type)) {
            writeListUntyped(reply, genericType, value, flags);
            return;
        }
        if (Map.class.isAssignableFrom(type)) {
            writeMap(reply, genericType, value, flags);
            return;
        }
        if (Parcelable.class.isAssignableFrom(type)) {
            if (value == null) {
                reply.writeInt(0);
                return;
            }
            final Parcelable parcelable = coerceParcelable(type, value);
            if (parcelable == null) {
                throw new IllegalArgumentException("map value type mismatch: declared "
                        + type.getName() + ", actual " + value.getClass().getName());
            }
            reply.writeInt(1);
            parcelable.writeToParcel(reply, flags);
            return;
        }
        throw new IllegalArgumentException("unsupported map value type: " + type.getName());
    }

    private static void writeArray(Parcel reply, Class<?> component, Object result) {
        if (component == String.class) {
            reply.writeStringArray((String[]) result);
        } else if (component == int.class || component == Integer.class) {
            reply.writeIntArray((int[]) result);
        } else if (component == long.class || component == Long.class) {
            reply.writeLongArray((long[]) result);
        } else if (component == byte.class || component == Byte.class) {
            reply.writeByteArray((byte[]) result);
        } else if (component == boolean.class || component == Boolean.class) {
            reply.writeBooleanArray((boolean[]) result);
        } else if (component == char.class || component == Character.class) {
            reply.writeCharArray((char[]) result);
        } else if (component == float.class || component == Float.class) {
            reply.writeFloatArray((float[]) result);
        } else if (component == double.class || component == Double.class) {
            reply.writeDoubleArray((double[]) result);
        } else if (Parcelable.class.isAssignableFrom(component)) {
            // AIDL 对 Parcelable 数组（含 out 参数）同样传 PARCELABLE_WRITE_RETURN_VALUE。
            if (result != null) {
                if (!(result instanceof Parcelable[])) {
                    throw new IllegalArgumentException("array type mismatch: declared "
                            + component.getName() + "[], actual " + result.getClass().getName());
                }
                for (Object item : (Parcelable[]) result) {
                    if (item != null && !component.isInstance(item)) {
                        // 数组元素与声明组件类型不符：客户端按组件类型的 CREATOR 逐项解析，
                        // 类型不符会读坏（与 writeParcelable 同一个理由）。
                        throw new IllegalArgumentException("array element type mismatch: "
                                + "declared " + component.getName() + ", actual "
                                + item.getClass().getName());
                    }
                }
            }
            reply.writeTypedArray((Parcelable[]) result, RETURN_VALUE);
        } else {
            reply.writeArray((Object[]) result);
        }
    }

    /**
     * {@code Parcel#writeTypedList} 的带 flag 版本（公开重载只有 flags=0 那个）。
     * 线上格式：长度 int（null 为 -1）+ 逐项 {@code writeTypedObject}（presence + 本体）。
     */
    private static void writeTypedList(Parcel reply, List<? extends Parcelable> list, int flags) {
        if (list == null) {
            reply.writeInt(-1);
            return;
        }
        final int size = list.size();
        reply.writeInt(size);
        for (int i = 0; i < size; i++) {
            final Parcelable item = list.get(i);
            if (item == null) {
                reply.writeInt(0);
            } else {
                reply.writeInt(1);
                item.writeToParcel(reply, flags);
            }
        }
    }

    private static void writeParcelable(Parcel reply, Class<?> declaredType, Object result)
            throws Exception {
        if (result == null) {
            reply.writeInt(0);
            return;
        }
        final Parcelable parcelable = coerceParcelable(declaredType, result);
        if (parcelable == null) {
            // 与 writeOutArg 同理：客户端按声明的 CREATOR 解析，类型不符必然读坏。
            // 典型事故：Android 16 上 IShortcutService.getShortcuts 声明返回
            // ParceledListSlice，hook 却返回了 AndroidFuture —— 客户端把 future 的
            // done/failed 标志当成列表长度与类名读，readParcelableCreator 返回 null，
            // 崩在 BaseParceledListSlice.readCreator。
            throw new IllegalArgumentException("return value type mismatch: declared "
                    + declaredType.getName() + ", actual " + result.getClass().getName());
        }
        reply.writeInt(1);
        parcelable.writeToParcel(reply, RETURN_VALUE);
    }

    /**
     * 把 hook 给的值对齐到方法声明的 Parcelable 类型。
     *
     * <p>只做两种安全转换：值本身就是声明类型的实例（含子类）；声明类型是
     * {@code ParceledListSlice} 而值是 {@code List}（hook 常直接返回列表，由这里补一层切片）。
     * 其余类型不符返回 {@code null}，由调用方抛异常 —— 绝不能把类型不符的对象硬写进 reply，
     * 客户端按声明的 CREATOR 解析会读坏（见 {@link #writeParcelable} 的注释）。</p>
     */
    private static Parcelable coerceParcelable(Class<?> declaredType, Object value) {
        if (value instanceof Parcelable && declaredType.isInstance(value)) {
            return (Parcelable) value;
        }
        if (value instanceof List && ParceledListSliceCompat.isParceledListSliceType(
                declaredType)) {
            final Object slice = ParceledListSliceCompat.create((List<?>) value);
            if (slice instanceof Parcelable && declaredType.isInstance(slice)) {
                return (Parcelable) slice;
            }
        }
        return null;
    }

    // ---------------------------------------------------------------- 小工具

    private static boolean asBoolean(Object result) {
        if (result instanceof Boolean) {
            return (Boolean) result;
        }
        if (result instanceof Number) {
            return ((Number) result).intValue() != 0;
        }
        return false;
    }

    private static int asInt(Object result) {
        if (result instanceof Number) {
            return ((Number) result).intValue();
        }
        if (result instanceof Boolean) {
            return ((Boolean) result) ? 1 : 0;
        }
        return 0;
    }

    private static long asLong(Object result) {
        if (result instanceof Number) {
            return ((Number) result).longValue();
        }
        return 0L;
    }

    private static Type elementTypeOf(Type genericType) {
        if (genericType instanceof ParameterizedType) {
            Type[] arguments = ((ParameterizedType) genericType).getActualTypeArguments();
            if (arguments.length == 1) {
                return arguments[0];
            }
        }
        return null;
    }

    /**
     * 取 {@code Map<K,V>} 的 value 类型 {@code V}；非泛型 Map 返回 null。
     */
    private static Type mapValueTypeOf(Type genericType) {
        if (genericType instanceof ParameterizedType) {
            Type[] arguments = ((ParameterizedType) genericType).getActualTypeArguments();
            if (arguments.length == 2) {
                return arguments[1];
            }
        }
        return null;
    }

    /**
     * {@link Type} 擦除后的 Class；通配符 / 类型变量解析不出时返回 null。
     */
    private static Class<?> rawOf(Type type) {
        if (type instanceof Class) {
            return (Class<?>) type;
        }
        if (type instanceof ParameterizedType) {
            Type raw = ((ParameterizedType) type).getRawType();
            return raw instanceof Class ? (Class<?>) raw : null;
        }
        if (type instanceof java.lang.reflect.WildcardType) {
            Type[] upper = ((java.lang.reflect.WildcardType) type).getUpperBounds();
            return upper.length > 0 ? rawOf(upper[0]) : null;
        }
        if (type instanceof java.lang.reflect.TypeVariable) {
            Type[] bounds = ((java.lang.reflect.TypeVariable<?>) type).getBounds();
            return bounds.length > 0 ? rawOf(bounds[0]) : null;
        }
        return null;
    }

    private static Parcelable.Creator<?> creatorOf(Class<?> type) {
        try {
            Field field = type.getField("CREATOR");
            Object value = field.get(null);
            if (value instanceof Parcelable.Creator) {
                return (Parcelable.Creator<?>) value;
            }
        } catch (Throwable ignored) {
            // 没有 CREATOR 的类型（例如框架内部匿名类）：交给调用方降级
        }
        return null;
    }

    /**
     * 读 {@code AttributionSource}。
     *
     * <p><b>不能</b>直接 {@code AttributionSource.CREATOR.createFromParcel(data)}：那条路径在
     * 构造器末尾会调 {@code enforceCallingUidAndPid()}，要求
     * {@code Binder.isDirectlyHandlingTransaction()} 为 true（只在真正跑过 native binder 事务的
     * 线程上才成立），且 source 里的 uid/pid 必须等于当前调用的调用方。我们在本地解码，
     * 两个条件都不满足 → {@code SecurityException}，整条 hook 报废。</p>
     *
     * <p>所以先读它真正承载数据的 {@code AttributionSourceState}（AIDL 生成的 Parcelable，
     * 没有那层校验），再用 public 的 {@code AttributionSource(AttributionSourceState)} 包回去。
     * 与 {@code ProviderCallBridge} 里那套做法一致 —— 那里已经在生产上验证过这条路可行。</p>
     */
    private static Object readAttributionSource(Parcel data, int variant, MethodInfo info)
            throws Exception {
        if ((variant & VARIANT_PARCELABLE_PRESENCE) != 0 && data.readInt() == 0) {
            return null;
        }
        return info.attributionSourceOf().createFromParcel(data);
    }

    private static MethodInfo infoOf(Method method) {
        MethodInfo info = methods.get(method);
        if (info == null) {
            MethodInfo created = new MethodInfo(method);
            info = methods.putIfAbsent(method, created);
            if (info == null) {
                info = created;
            }
        }
        return info;
    }

    /**
     * 方法级缓存：参数/返回类型、CREATOR、$Stub.asInterface、已命中的编码变体。
     */
    private static final class MethodInfo {
        final Method method;
        final Class<?>[] rawTypes;
        final Type[] genericTypes;
        /**
         * -1 表示还没锁定编码变体。
         */
        volatile int variant = -1;

        private final Map<Class<?>, Parcelable.Creator<?>> creators = new HashMap<>();
        private final Map<Class<?>, Method> asInterfaces = new HashMap<>();
        /**
         * {@code AttributionSource} 的「跳过 enforceCallingUidAndPid」读取器，见 {@link #attributionSourceOf()}。
         */
        private volatile Parcelable.Creator<?> attributionSource;

        MethodInfo(Method method) {
            this.method = method;
            this.rawTypes = method.getParameterTypes();
            this.genericTypes = method.getGenericParameterTypes();
        }

        Parcelable.Creator<?> creatorOf(Class<?> type) {
            synchronized (creators) {
                Parcelable.Creator<?> creator = creators.get(type);
                if (creator == null) {
                    creator = AidlParcelCodec.creatorOf(type);
                    if (creator == null) {
                        throw new IllegalStateException("no CREATOR on " + type.getName());
                    }
                    creators.put(type, creator);
                }
                return creator;
            }
        }

        Object asInterfaceOf(Class<?> type, IBinder binder) throws Exception {
            Method asInterface;
            synchronized (asInterfaces) {
                asInterface = asInterfaces.get(type);
                if (asInterface == null) {
                    Class<?> stub = Class.forName(type.getName() + "$Stub");
                    try {
                        asInterface = stub.getMethod("asInterface", IBinder.class);
                    } catch (NoSuchMethodException e) {
                        asInterface = stub.getDeclaredMethod("asInterface", IBinder.class);
                        asInterface.setAccessible(true);
                    }
                    asInterfaces.put(type, asInterface);
                }
            }
            return asInterface.invoke(null, binder);
        }

        /**
         * 构造 {@code AttributionSource} 的「跳过校验」通道。
         *
         * <p>反射拿到 {@code AttributionSourceState.CREATOR} 与
         * {@code AttributionSource(AttributionSourceState)} 构造器，把两者包成一个
         * {@link Parcelable.Creator}：调用方看到的仍然是「从 Parcel 造一个 AttributionSource」，
         * 但绕过了 {@code enforceCallingUidAndPid()}。构造一次就缓存。</p>
         */
        Parcelable.Creator<?> attributionSourceOf() throws Exception {
            synchronized (creators) {
                Parcelable.Creator<?> cached = attributionSource;
                if (cached != null) {
                    return cached;
                }
                final Class<?> sourceClass = Class.forName(ATTRIBUTION_SOURCE);
                final Class<?> stateClass = Class.forName(ATTRIBUTION_SOURCE + "State");
                final java.lang.reflect.Constructor<?> ctor =
                        sourceClass.getConstructor(stateClass);
                final Object stateCreator = stateClass.getField("CREATOR").get(null);
                final Method createFromParcel = Parcelable.Creator.class
                        .getMethod("createFromParcel", Parcel.class);
                ctor.setAccessible(true);
                cached = new Parcelable.Creator<Object>() {
                    @Override
                    public Object createFromParcel(Parcel source) {
                        try {
                            Object state = createFromParcel.invoke(stateCreator, source);
                            return ctor.newInstance(state);
                        } catch (Throwable t) {
                            throw new IllegalStateException("cannot read " + ATTRIBUTION_SOURCE, t);
                        }
                    }

                    @Override
                    public Object[] newArray(int size) {
                        return new Object[size];
                    }
                };
                attributionSource = cached;
                return cached;
            }
        }
    }
}
