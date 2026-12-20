package xin.micro.blackbox.client.hook.env;

import mirror.android.ddm.DdmHandleAppNameJBMR1;

/** 访客进程名同步到 ART（Process.setArgV0 与 DDMS app name），只设一次。 */
public class VirtualRuntime {
    private static String processName;

    public static void setupRuntime(String processName) {
        if (VirtualRuntime.processName != null) {
            return;
        }
        VirtualRuntime.processName = processName;
        mirror.android.os.Process.setArgV0.call(processName);
        DdmHandleAppNameJBMR1.setAppName.call(processName, 0);
    }
}
