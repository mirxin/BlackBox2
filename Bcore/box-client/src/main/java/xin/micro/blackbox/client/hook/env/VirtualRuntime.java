package xin.micro.blackbox.client.hook.env;

import android.os.Build;

import mirror.android.ddm.DdmHandleAppName;
import mirror.android.ddm.DdmHandleAppNameJBMR1;

/**
 * @author Lody
 * <p>
 * 访客进程的 Runtime 环境设置：把进程名同步到 ART 的进程视图（{@code Process.setArgV0} 与
 * DDMS 的 app name）。其余历史遗留 API 已无调用方，删除。
 */
public class VirtualRuntime {

    private static String processName;

    /**
     * 设置当前进程名；重复调用只做第一次（与旧实现一致）。
     */
    public static void setupRuntime(String processName) {
        if (VirtualRuntime.processName != null) {
            return;
        }
        VirtualRuntime.processName = processName;
        mirror.android.os.Process.setArgV0.call(processName);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            DdmHandleAppNameJBMR1.setAppName.call(processName, 0);
        } else {
            DdmHandleAppName.setAppName.call(processName);
        }
    }
}
