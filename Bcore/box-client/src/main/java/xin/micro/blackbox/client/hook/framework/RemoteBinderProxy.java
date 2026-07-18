package xin.micro.blackbox.client.hook.framework;

import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.IBinder.DeathRecipient;
import android.util.Log;
import java.io.FileDescriptor;

/**
 * 远程Binder代理 - 返回null强制使用transact
 * 注意：这个类同时实现了IInterface，以避免类型转换错误
 */
public class RemoteBinderProxy implements IBinder, IInterface {
    private static final String TAG = "RemoteBinderProxy";
    private static final int FIRST_CALL_TRANSACTION = 1;

    private IBinder mBaseBinder;
    private Object mBasePm;

    public RemoteBinderProxy(IBinder baseBinder, Object basePm) {
        mBaseBinder = baseBinder;
        mBasePm = basePm;
    }

    // IInterface 方法
    @Override
    public IBinder asBinder() {
        return this;
    }

    // IBinder 方法
    @Override
    public boolean transact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        Log.d(TAG, "RemoteBinderProxy.transact: code=" + code);

        // 尝试拦截特定的方法调用
        switch (code) {
            case FIRST_CALL_TRANSACTION: // getApplicationInfo 等
                Log.d(TAG, "Intercepted getApplicationInfo transaction");
                break;
        }

        return mBaseBinder.transact(code, data, reply, flags);
    }

    @Override
    public String getInterfaceDescriptor() throws RemoteException {
        return mBaseBinder.getInterfaceDescriptor();
    }

    @Override
    public boolean pingBinder() {
        return mBaseBinder.pingBinder();
    }

    @Override
    public boolean isBinderAlive() {
        return mBaseBinder.isBinderAlive();
    }

    @Override
    public IInterface queryLocalInterface(String descriptor) {
        Log.d(TAG, "RemoteBinderProxy.queryLocalInterface: " + descriptor);
        // 关键：返回null强制使用transact
        return null;
    }

    @Override
    public void dump(FileDescriptor fd, String[] args) throws RemoteException {
        mBaseBinder.dump(fd, args);
    }

    @Override
    public void dumpAsync(FileDescriptor fd, String[] args) throws RemoteException {
        mBaseBinder.dumpAsync(fd, args);
    }

    @Override
    public void linkToDeath(DeathRecipient recipient, int flags) throws RemoteException {
        mBaseBinder.linkToDeath(recipient, flags);
    }

    @Override
    public boolean unlinkToDeath(DeathRecipient recipient, int flags) {
        return mBaseBinder.unlinkToDeath(recipient, flags);
    }
}
