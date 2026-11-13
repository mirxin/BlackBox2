package xin.micro.blackbox.client.hook.provider;

import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ProviderInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.Parcelable;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.PathRedirect;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.client.managers.BStorageManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 4/18/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>访客 URI → 宿主 FileProvider URI 的转换层。</p>
 *
 * <p>为什么必须有这一层：真正做授权的是系统 server 的
 * {@code UriGrantsManagerService#checkGrantUriPermissionFromIntentUnlocked}，它按
 * 「authority 属于哪个应用的 uid」判断发起这次 Binder 调用的进程（宿主 uid）有没有资格
 * 把该 URI 授权给第三方。访客的 provider 在真实 PMS 里从未安装，所以宿主对
 * {@code content://<访客包名>.xxx} 没有任何授权资格，一走到真实系统就抛
 * {@code SecurityException: UID <host> does not have permission to content://...}，
 * 而且它抛在 Binder 事务里（表现为 InvocationTargetException 包裹的 RuntimeException），
 * 访客进程直接被杀。</p>
 *
 * <p>访客的 provider 本身是装在虚拟环境里的（{@code BClient.getProviders()}），文件内容
 * 也真实存在，所以正确做法是：把访客 URI 反解成文件，再换成宿主自己那个
 * {@code <host>.blackbox.FileProvider} 的 URI —— 宿主是它的 owner，系统授权检查自然通过。</p>
 */
public class FileProviderHandler {

    private static final String TAG = "FileProviderHandler";

    /**
     * 递归处理 chooser 内层 intent 的深度上限。正常分享最多是
     * {@code ACTION_CHOOSER[EXTRA_INTENT = ACTION_SEND[EXTRA_STREAM]]} 两层，
     * 留一层余量就够；再深的只可能是恶意构造的自引用结构。
     */
    private static final int MAX_DEPTH = 3;

    /** intent 上所有与 URI 授权相关的标志位（判断「访客原本是否要授权给接收方」）。 */
    private static final int URI_GRANT_FLAGS = Intent.FLAG_GRANT_READ_URI_PERMISSION
            | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
            | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION;

    /**
     * 兼容旧调用点：只换 data，换不了就原样返回。
     *
     * <p>新代码请用 {@link #sanitizeIntent(Intent)} —— 分享场景里 URI 主要藏在
     * ClipData 和 EXTRA_STREAM 里，只换 data 一个都覆盖不到。</p>
     */
    public static Uri convertFileUri(Context context, Uri uri) {
        Uri converted = convertGuestUri(context, uri);
        return converted != null ? converted : uri;
    }

    /**
     * 把 intent 里所有属于访客的 content:// / file:// URI 换成宿主 FileProvider 的 URI。
     *
     * <p>覆盖位置：{@code Intent#getData()}、{@code ClipData}、{@code EXTRA_STREAM}
     * （单个 Uri 或 {@code ArrayList<Uri>}）、以及递归处理 chooser 的
     * {@code EXTRA_INTENT} 与 {@code EXTRA_INITIAL_INTENTS}。分享/安装的 URI 几乎都分布在
     * 后三处 —— 框架在 {@code Intent#migrateExtraStreamToClipData()} 里会把 EXTRA_STREAM
     * 搬到 ClipData，所以两处都得看。</p>
     *
     * <p>返回原对象表示什么都没改；有改动时返回浅拷贝，避免污染访客还在复用的 Intent
     * （访客拿到 startActivity 返回后可能继续用同一个 intent 对象）。</p>
     */
    public static Intent sanitizeIntent(Intent intent) {
        if (intent == null || !BuildCompat.isN()) {
            return intent;
        }
        return sanitizeDepth(intent, 0);
    }

    /**
     * 单条 URI 的转换入口。
     *
     * @return 转换后的宿主 URI；{@code null} 表示这条 URI 不需要转换（不是访客的）或
     *         转换不出来 —— 调用方需要自己决定是保留原样还是丢弃。
     */
    public static Uri convertGuestUri(Context context, Uri uri) {
        if (uri == null || !BuildCompat.isN()) {
            return null;
        }
        return convertGuestUriInternal(context, uri);
    }

    /** 这个 URI 是否指向访客自己（虚拟环境内）的 provider。 */
    public static boolean isGuestUri(Uri uri) {
        if (uri == null) {
            return false;
        }
        String scheme = uri.getScheme();
        if ("content".equals(scheme)) {
            return isGuestAuthority(uri.getAuthority());
        }
        return false;
    }

    private static boolean isGuestAuthority(String authority) {
        if (authority == null) {
            return false;
        }
        List<ProviderInfo> providers = BClient.getProviders();
        if (providers == null) {
            return false;
        }
        for (ProviderInfo provider : providers) {
            if (provider != null && authority.equals(provider.authority)) {
                return true;
            }
        }
        return false;
    }

    private static Intent sanitizeDepth(Intent intent, int depth) {
        Intent copy = new Intent(intent);
        // Intent(Intent) 只做 Bundle 的浅拷贝，不继承 ClassLoader：不补这一步，
        // 访客 Intent 里带的自定义 Parcelable extra 在新的 Bundle 里会反序列化失败。
        Bundle source = intent.getExtras();
        if (source != null) {
            ClassLoader loader = source.getClassLoader();
            if (loader != null) {
                copy.setExtrasClassLoader(loader);
            }
        }
        return sanitizeInPlace(copy, depth) ? copy : intent;
    }

    private static boolean sanitizeInPlace(Intent intent, int depth) {
        Context context = hostContext();
        if (context == null) {
            return false;
        }
        final boolean grantUris = (intent.getFlags() & URI_GRANT_FLAGS) != 0;
        boolean changed = false;

        Uri data = intent.getData();
        if (data != null) {
            Uri converted = convertGuestUriInternal(context, data);
            if (converted != null) {
                // 必须用 setDataAndType：setData 会把 mType 清空，APK 安装这类靠
                // type 命中 resolveActivity 的 intent 会因此解析失败。
                intent.setDataAndType(converted, intent.getType());
                changed = true;
            } else if (isGuestUri(data)) {
                Log.w(TAG, "drop unconvertible intent data: " + data);
                // setData(null) 会顺手把 mType 清空，这里用 setDataAndType 保住 type。
                intent.setDataAndType(null, intent.getType());
                changed = true;
            }
        }

        changed |= sanitizeClipData(intent, context);
        changed |= sanitizeExtras(intent, context, depth);

        if (changed && !grantUris) {
            // 换成了宿主 FileProvider 的 URI，但访客原本没带授权标志：目标应用拿到
            // 一个读不了的 URI 等于分享失败，补一个读权限（写权限仍由访客自己决定）。
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        }
        return changed;
    }

    private static boolean sanitizeClipData(Intent intent, Context context) {
        ClipData clip = intent.getClipData();
        if (clip == null || clip.getItemCount() == 0) {
            return false;
        }
        ArrayList<ClipData.Item> items = new ArrayList<>(clip.getItemCount());
        boolean changed = false;
        for (int i = 0; i < clip.getItemCount(); i++) {
            ClipData.Item item = clip.getItemAt(i);
            Uri uri = item.getUri();
            if (uri == null) {
                items.add(item);
                continue;
            }
            Uri converted = convertGuestUriInternal(context, uri);
            if (converted != null) {
                items.add(new ClipData.Item(converted));
                changed = true;
            } else if (isGuestUri(uri)) {
                // 反解不出文件的访客 URI 留着必然会崩（见类注释），只能丢弃这一条。
                Log.w(TAG, "drop unconvertible clip uri: " + uri);
                changed = true;
            } else {
                items.add(item);
            }
        }
        if (!changed) {
            return false;
        }
        if (items.isEmpty()) {
            intent.setClipData(null);
            return true;
        }
        ClipData replaced = new ClipData(clip.getDescription(), items.get(0));
        for (int i = 1; i < items.size(); i++) {
            replaced.addItem(items.get(i));
        }
        intent.setClipData(replaced);
        return true;
    }

    @SuppressWarnings("deprecation") // Bundle#get 是唯一能取到 ArrayList<Uri> 原值的方式
    private static boolean sanitizeExtras(Intent intent, Context context, int depth) {
        Bundle extras = intent.getExtras();
        if (extras == null) {
            return false;
        }
        boolean changed = false;

        // EXTRA_STREAM 在 Android 6+ 会被 migrateExtraStreamToClipData 搬进 ClipData，
        // 但搬不搬取决于标志位与调用路径，两处都得处理。注意用 Bundle#get 取原值：
        // getParcelableExtra 遇到 ArrayList<Uri> 会直接 ClassCastException。
        Object stream = extras.get(Intent.EXTRA_STREAM);
        if (stream instanceof Uri) {
            Uri uri = (Uri) stream;
            Uri converted = convertGuestUriInternal(context, uri);
            if (converted != null) {
                intent.putExtra(Intent.EXTRA_STREAM, converted);
                changed = true;
            } else if (isGuestUri(uri)) {
                Log.w(TAG, "drop unconvertible EXTRA_STREAM: " + uri);
                intent.removeExtra(Intent.EXTRA_STREAM);
                changed = true;
            }
        } else if (stream instanceof ArrayList) {
            ArrayList<?> list = (ArrayList<?>) stream;
            ArrayList<Parcelable> replaced = new ArrayList<>(list.size());
            boolean listChanged = false;
            for (Object element : list) {
                if (element instanceof Uri) {
                    Uri converted = convertGuestUriInternal(context, (Uri) element);
                    if (converted != null) {
                        replaced.add(converted);
                        listChanged = true;
                        continue;
                    }
                    if (isGuestUri((Uri) element)) {
                        Log.w(TAG, "drop unconvertible EXTRA_STREAM item: " + element);
                        listChanged = true;
                        continue;
                    }
                }
                if (element instanceof Parcelable) {
                    replaced.add((Parcelable) element);
                }
            }
            if (listChanged) {
                intent.putParcelableArrayListExtra(Intent.EXTRA_STREAM, replaced);
                changed = true;
            }
        }

        if (depth < MAX_DEPTH) {
            Object nested = extras.get(Intent.EXTRA_INTENT);
            if (nested instanceof Intent) {
                Intent inner = sanitizeDepth((Intent) nested, depth + 1);
                if (inner != (Intent) nested) {
                    intent.putExtra(Intent.EXTRA_INTENT, inner);
                    changed = true;
                }
            }
            Object initial = extras.get(Intent.EXTRA_INITIAL_INTENTS);
            if (initial instanceof Parcelable[]) {
                Parcelable[] array = (Parcelable[]) initial;
                Parcelable[] replaced = new Parcelable[array.length];
                boolean arrayChanged = false;
                for (int i = 0; i < array.length; i++) {
                    if (array[i] instanceof Intent) {
                        Intent inner = sanitizeDepth((Intent) array[i], depth + 1);
                        replaced[i] = inner;
                        arrayChanged |= inner != array[i];
                    } else {
                        replaced[i] = array[i];
                    }
                }
                if (arrayChanged) {
                    intent.putExtra(Intent.EXTRA_INITIAL_INTENTS, replaced);
                    changed = true;
                }
            }
        }
        return changed;
    }

    private static Uri convertGuestUriInternal(Context context, Uri uri) {
        final String scheme = uri.getScheme();
        if ("content".equals(scheme)) {
            if (!isGuestAuthority(uri.getAuthority())) {
                return null;
            }
            File file = resolveGuestFile(context, uri);
            return file == null ? null : toHostUri(file);
        }
        if ("file".equals(scheme)) {
            // file:// 也必须换：带 grant 标志的 file URI 交给真实系统时，
            // UriGrantsManagerService 同样按「路径是否在调用方自己的目录下」查，
            // 访客的虚拟路径不在宿主的真实目录里，一样抛 SecurityException。
            String path = uri.getPath();
            if (path == null || path.isEmpty() || path.charAt(0) != '/') {
                return null;
            }
            File file = new File(mapToRealPath(path));
            if (!file.isAbsolute()) {
                return null;
            }
            // 必须先确认访客自己看得见这个文件。host 侧 FileProvider 是拿宿主 uid 打开的，
            // 不加这道判断，访客就能把一个自己读不到的绝对路径（比如别的应用的私有目录）
            // 包成宿主 URI 骗宿主替它读出来。
            if (!file.exists()) {
                return null;
            }
            return toHostUri(file);
        }
        return null;
    }

    /** 访客逻辑路径 → 宿主能直接打开的虚拟真实路径（未命中映射时原样返回）。 */
    private static String mapToRealPath(String path) {
        String mapped = PathRedirect.mapPath(path);
        return mapped != null ? mapped : path;
    }

    private static File resolveGuestFile(Context context, Uri uri) {
        String authority = uri.getAuthority();
        List<ProviderInfo> providers = BClient.getProviders();
        if (providers != null) {
            for (ProviderInfo provider : providers) {
                if (provider == null || provider.authority == null
                        || !provider.authority.equals(authority)) {
                    // 按 authority 预过滤：以前是拿每条 URI 去试每个 provider，
                    // 全靠 getFileForUri 抛异常兜底，既慢又会把匹配错误的文件算进来。
                    continue;
                }
                try {
                    File file = FileProvider.getFileForUri(context, provider.authority, uri);
                    if (file != null && file.exists()) {
                        return file;
                    }
                } catch (Throwable ignored) {
                    // provider 的 <paths> 没覆盖到这个文件，走下面的兜底
                }
            }
        }
        File byPath = resolveFileByPath(uri);
        return byPath != null ? byPath : resolveFileByOpening(context, uri);
    }

    /**
     * 兜底二：把 URI 的 path 当绝对路径试试。
     *
     * <p>很多第三方 FileProvider（MT 管理器这类）直接把绝对路径拼进 URI，
     * {@code content://pkg.fp/storage/emulated/0/a/b} 对应文件 {@code /storage/emulated/0/a/b}。
     * 这种 provider 的 {@code <paths>} 往往只有 {@code <root-path path="."/>}，
     * 走 {@link FileProvider#getFileForUri} 也能解出来，但当它把 root 命名为
     * {@code storage} 之类的别名时，两步都对不上，这里按路径直读最省事。</p>
     */
    private static File resolveFileByPath(Uri uri) {
        String path = uri.getPath();
        if (path == null || path.isEmpty() || path.charAt(0) != '/') {
            return null;
        }
        File file = new File(path);
        try {
            return file.exists() ? file : null;
        } catch (Throwable t) {
            return null;
        }
    }

    /**
     * 兜底：让访客自己的 provider 真打开一次，再从 {@code /proc/self/fd/<n>} 反查真实路径。
     *
     * <p>为什么需要它：{@code <paths>} 里没声明的路径（MT 管理器这类会把一长串内部目录
     * 编进 URI）反解时直接抛 IllegalArgumentException，可文件确实存在、也确实该共享出去。</p>
     */
    private static File resolveFileByOpening(Context context, Uri uri) {
        ParcelFileDescriptor pfd = null;
        try {
            pfd = context.getContentResolver().openFileDescriptor(uri, "r");
            if (pfd == null) {
                return null;
            }
            String real = Os.readlink("/proc/self/fd/" + pfd.getFd());
            if (real == null || real.isEmpty()) {
                return null;
            }
            int deleted = real.indexOf(" (deleted)");
            if (deleted > 0) {
                real = real.substring(0, deleted);
            }
            File file = new File(real);
            return file.isAbsolute() ? file : null;
        } catch (Throwable t) {
            return null;
        } finally {
            if (pfd != null) {
                try {
                    pfd.close();
                } catch (Throwable ignored) {
                }
            }
        }
    }

    /**
     * 文件 → 宿主 FileProvider URI。
     *
     * <p>为什么先 {@link PathRedirect#mapPath}：访客进程里 {@code getCanonicalPath()} 会被
     * native 的 readlink 反查改回逻辑路径（{@code /storage/emulated/0/...}），而真正能
     * 读到这份数据的是虚拟树里的那份文件。server 侧 FileProvider 的 root 含
     * {@code root-path "/"}，所以虚拟绝对路径可以直接编码进 URI。</p>
     */
    private static Uri toHostUri(File file) {
        String path = mapToRealPath(file.getAbsolutePath());
        try {
            Uri viaService = BStorageManager.get().getUriForFile(path);
            if (viaService != null) {
                return viaService;
            }
        } catch (Throwable ignored) {
            // 服务端没起来 / binder 断开，退回本地构造
        }
        Context context = hostContext();
        if (context == null) {
            return null;
        }
        try {
            return FileProvider.getUriForFile(context, StubManifest.getStubFileProvider(),
                    new File(path));
        } catch (Throwable t) {
            Log.w(TAG, "getUriForFile failed: " + path, t);
            return null;
        }
    }

    private static Context hostContext() {
        Context context = BClient.getApplication();
        if (context == null) {
            context = ProcessCore.getInstance().getContext();
        }
        return context;
    }
}
