package xin.micro.blackbox;

import static xin.micro.blackbox.BEnvironmentX.JUNIT_JAR;

import android.app.ActivityManager;
import android.content.Context;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import org.lsposed.hiddenapibypass.HiddenApiBypass;

import java.io.IOException;
import java.io.InputStream;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.client.managers.ServicesMain;
import xin.micro.blackbox.server.DaemonService;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.server.link.LinkEncapsulation;
import xin.micro.blackbox.share.ServicesNames;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.SystemLibraryCompat;

public class IronCore {
    public static final String TAG = "IronCore";
    private static final IronCore INSTANCE = new IronCore();
    private Context context;
    private ProcessType processType;
    public static IronCore getInstance() {
        return INSTANCE;
    }

    private IronCore() {

    }
    public void doAttachBaseContext(Context context) {
        this.context = context;
        String processName = getProcessName(this.context);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            HiddenApiBypass.addHiddenApiExemptions(""); //绕过Android 14+的Hidden API限制
        }

        if (processName.equals(this.getHostPackageName())) {
            this.processType = ProcessType.Main;//主线程
        } else if (processName.endsWith(this.context.getString(R.string.black_box_service_name))) {
            this.processType = ProcessType.Server;//服务进程
        } else {
            this.processType = ProcessType.BAppClient;//虚拟APP
        }
        // Legacy Init
        ProcessCore.getInstance().init(context,processType);
        BlackBoxCore.get().doAttachBaseContext(context);


        // every process try start DaemonService
        if (this.processType == ProcessType.Server) {
            ServiceCore.init(this.context);
            LinkEncapsulation.init();
        }
        if (this.processType == ProcessType.Main) {
            DaemonService.keepAlive(this.context);
            initJarEnv();
        }
        if (this.processType == ProcessType.BAppClient) {
            DaemonService.keepAlive(this.context);
            ClientCore.init(this.context);
            HookManager.get().init();
        }
        DaemonService.start(this.context);
    }
    public void doCreate() {
        if (isVirtualProcess()) {
            ContentProviderDelegate.init();
        }
        if (isMainProcess()) {
            DaemonService.start(this.context);
        }
        if (!isServerProcess()) {
            initService();
        }
    }

    /** 需要在本进程内预热（提前建立 binder 连接）的系统服务。 */
    private static final String[] PRELOAD_SERVICES = {
            ServicesNames.ACTIVITY_MANAGER,
            ServicesNames.PACKAGE_MANAGER,
            ServicesNames.STORAGE_MANAGER,
            ServicesNames.JOB_MANAGER,
    };

    // must ProcessType != Service
    private void initService() {
        ServicesMain servicesMain = ServicesMain.getInstance();
        for (String serviceName : PRELOAD_SERVICES) {
            try {
                servicesMain.getService(serviceName);
            } catch (Exception e) {
                Log.e(TAG, "[BlackBoxCore] initService: failed to fetch " + serviceName, e);
            }
        }
    }

    private void initJarEnv() {
        try {
            InputStream open = context.getAssets().open("junit.jar");
            FileUtils.copyFile(open, JUNIT_JAR);
            // Android 14+ 的 ART 拒绝加载当前 uid 可写的 dex，落地后立刻置为只读
            SystemLibraryCompat.ensureReadOnly(JUNIT_JAR);
        } catch (IOException e) {
            e.printStackTrace();
        }
    }

    // getter & setter
    public String getHostPackageName() {
        return context.getPackageName();
    }

    public boolean isVirtualProcess() {
        return processType == ProcessType.BAppClient;
    }

    public boolean isMainProcess() {
        return processType == ProcessType.Main;
    }

    public boolean isServerProcess() {
        return processType == ProcessType.Server;
    }
    private static String getProcessName(Context context) {
        int pid = Process.myPid();
        String processName = null;
        ActivityManager am = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
        for (ActivityManager.RunningAppProcessInfo info : am.getRunningAppProcesses()) {
            if (info.pid == pid) {
                processName = info.processName;
                break;
            }
        }
        if (processName == null) {
            throw new RuntimeException("processName = null");
        }
        return processName;
    }

}
