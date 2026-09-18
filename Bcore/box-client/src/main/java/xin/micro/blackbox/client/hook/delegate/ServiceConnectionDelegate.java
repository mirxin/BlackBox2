package xin.micro.blackbox.client.hook.delegate;

import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.os.IBinder;
import android.os.RemoteException;

import java.util.HashMap;
import java.util.Map;

import mirror.android.app.IServiceConnectionBaklava;
import mirror.android.app.IServiceConnectionO;
import xin.micro.blackbox.utils.compat.BuildCompat;

public class ServiceConnectionDelegate extends IServiceConnection.Stub {
    private static final Map<IBinder, ServiceConnectionDelegate> m = new HashMap<>();
    private IServiceConnection mConn;
    private ComponentName mComponentName;

    private ServiceConnectionDelegate(IServiceConnection mConn, ComponentName targetComponent) {
        this.mConn = mConn;
        this.mComponentName = targetComponent;
    }

    public static ServiceConnectionDelegate getDelegate(IBinder iBinder) {
        return m.get(iBinder);
    }

    public static IServiceConnection createProxy(IServiceConnection base, Intent intent) {
        final IBinder iBinder = base.asBinder();
        ServiceConnectionDelegate delegate = m.get(iBinder);
        if (delegate == null) {
            try {
                iBinder.linkToDeath(new IBinder.DeathRecipient() {
                    @Override
                    public void binderDied() {
                        m.remove(iBinder);
                        iBinder.unlinkToDeath(this, 0);
                    }
                }, 0);
            } catch (RemoteException e) {
                e.printStackTrace();
            }
            delegate = new ServiceConnectionDelegate(base, intent.getComponent());
            m.put(iBinder, delegate);
        }
        return delegate;
    }

    // Android 8.0 ~ 15 的旧签名
    @Override
    public void connected(ComponentName name, IBinder service) throws RemoteException {
        connected(name, service, false);
    }

    // Android 16 (Baklava) 的新签名
    // 编译 SDK < 36 时不能加 @Override，否则报“方法不会覆盖或实现超类型的方法”
    public void connected(ComponentName name, IBinder service, Object session, boolean dead) throws RemoteException {
        if (BuildCompat.isOreo()) {
            if (IServiceConnectionBaklava.connected != null) {
                IServiceConnectionBaklava.connected.call(mConn, mComponentName, service, session, dead);
            } else {
                IServiceConnectionO.connected.call(mConn, mComponentName, service, dead);
            }
        } else {
            mConn.connected(name, service);
        }
    }

    // 旧版本转发逻辑
    public void connected(ComponentName name, IBinder service, boolean dead) throws RemoteException {
        if (BuildCompat.isOreo()) {
            IServiceConnectionO.connected.call(mConn, mComponentName, service, dead);
        } else {
            mConn.connected(name, service);
        }
    }
}