package xin.micro.blackbox.client.hook.proxies.persistent_data_block;

import mirror.android.os.ServiceManager;
import mirror.android.service.persistentdata.IPersistentDataBlockService;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;

/**
 * Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.persistent_data_block.PersistentDataBlockServiceStub}.
 *
 * <p>Hides the persistent data block (used for factory reset protection / OEM unlock state) from
 * virtual apps.</p>
 */
public class PersistentDataBlockServiceStub extends BinderInvocationStub {

    private static final String SERVICE = "persistent_data_block";

    public PersistentDataBlockServiceStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return IPersistentDataBlockService.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ResultStaticMethodHook("write", -1));
        addMethodHook(new ResultStaticMethodHook("read", new byte[0]));
        addMethodHook(new ResultStaticMethodHook("wipe", null));
        addMethodHook(new ResultStaticMethodHook("getDataBlockSize", 0));
        addMethodHook(new ResultStaticMethodHook("getMaximumDataBlockSize", 0));
        addMethodHook(new ResultStaticMethodHook("setOemUnlockEnabled", 0));
        addMethodHook(new ResultStaticMethodHook("getOemUnlockEnabled", false));
    }
}
