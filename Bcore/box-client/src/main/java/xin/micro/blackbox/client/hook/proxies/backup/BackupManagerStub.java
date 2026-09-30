package xin.micro.blackbox.client.hook.proxies.backup;

import mirror.android.app.backup.IBackupManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.backup.BackupManagerStub}.
 *
 * <p>Disables the backup service for vapps: backup callbacks are swallowed and transports appear
 * empty.</p>
 */
public class BackupManagerStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "backup";

    public BackupManagerStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        return IBackupManager.Stub.asInterface.call(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE_NAME);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ResultStaticMethodHook("dataChanged", null));
        addMethodHook(new ResultStaticMethodHook("clearBackupData", null));
        addMethodHook(new ResultStaticMethodHook("agentConnected", null));
        addMethodHook(new ResultStaticMethodHook("agentDisconnected", null));
        addMethodHook(new ResultStaticMethodHook("restoreAtInstall", null));
        addMethodHook(new ResultStaticMethodHook("setBackupEnabled", null));
        addMethodHook(new ResultStaticMethodHook("setBackupProvisioned", null));
        addMethodHook(new ResultStaticMethodHook("backupNow", null));
        addMethodHook(new ResultStaticMethodHook("fullBackup", null));
        addMethodHook(new ResultStaticMethodHook("fullTransportBackup", null));
        addMethodHook(new ResultStaticMethodHook("fullRestore", null));
        addMethodHook(new ResultStaticMethodHook("acknowledgeFullBackupOrRestore", null));
        addMethodHook(new ResultStaticMethodHook("getCurrentTransport", null));
        addMethodHook(new ResultStaticMethodHook("listAllTransports", new String[0]));
        addMethodHook(new ResultStaticMethodHook("selectBackupTransport", null));
        addMethodHook(new ResultStaticMethodHook("isBackupEnabled", false));
        addMethodHook(new ResultStaticMethodHook("setBackupPassword", true));
        addMethodHook(new ResultStaticMethodHook("hasBackupPassword", false));
        addMethodHook(new ResultStaticMethodHook("beginRestoreSession", null));
        if (BuildCompat.isOreo()) {
            addMethodHook(new ResultStaticMethodHook("selectBackupTransportAsync", null));
        }
        if (BuildCompat.isPie()) {
            addMethodHook(new ResultStaticMethodHook("updateTransportAttributes", null));
        }
    }
}
