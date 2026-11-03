package xin.micro.blackbox.client.hook.base;

import android.content.pm.PackageManager;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.AllFilesAccess;

/**
 * 权限检查侧的「所有文件访问」放行。
 *
 * <p>覆盖三条入口，它们的参数布局不同，但权限名都是唯一的，所以按「参数里有没有
 * {@code android.permission.MANAGE_EXTERNAL_STORAGE}」判定：</p>
 *
 * <ul>
 *   <li>{@code IActivityManager.checkPermission / checkPermissionForDevice}
 *       （{@code Context.checkSelfPermission} / {@code PermissionManager} 的最终落点）；</li>
 *   <li>{@code IPermissionManager.checkPermission(pkg, perm, deviceId, userId)}
 *       与 {@code checkUidPermission(uid, perm, deviceId)}
 *       （{@code PackageManager.checkPermission} / {@code ActivityManager.checkComponentPermission}）；</li>
 *   <li>老 ROM 上 {@code IPackageManager.checkPermission(perm, pkg)} /
 *       {@code checkUidPermission(uid, perm)}。</li>
 * </ul>
 *
 * <p>其它权限一律原样透传 —— 只伪造这一个权限，避免把整个权限体系打开。</p>
 */
public class AllFilesAccessPermissionHook extends StaticMethodHook {

    public AllFilesAccessPermissionHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        if (AllFilesAccess.isSupported()
                && AllFilesAccess.hasManageExternalStoragePermission(args)) {
            return PackageManager.PERMISSION_GRANTED;
        }
        return super.hook(who, method, args);
    }
}
