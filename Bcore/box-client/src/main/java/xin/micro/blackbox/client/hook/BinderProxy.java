package xin.micro.blackbox.client.hook;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;

import java.io.FileDescriptor;

/**
 * 一个“真” android.os.Binder 外壳，用来包住 BlackBox 生成的 IBinder 动态代理。
 *
 * <p>
 * {@link BinderInvocationStub} 只是 {@code implements IBinder}，
 * 更早的 {@code BinderInvocationStubX#proxyBinder}（已删除，PackageManager 那套迁到 native
 * 拦截后无人使用）更是直接对 IBinder 做 {@code Proxy.newProxyInstance}。这两者都不是
 * {@code android.os.Binder} 的子类，
 * 没有 native binder 指针。一旦被 {@code Parcel.writeStrongBinder()} 写进 Parcel，
 * framework 会打印：
 *
 * <pre>
 * JavaBinder: ibinderForJavaObject: 0x... is not a Binder object
 * E Parcel  : Native binder in markForBinder is null for non-null jobject
 * </pre>
 *
 * 并把 binder 序列化成 null，导致跨进程传出去的服务代理直接丢失。
 *
 * <p>
 * 本类本身是本地 Binder，可以安全序列化；所有调用都转发给原始 binder，
 * 而 {@link #queryLocalInterface(String)} 仍然返回被 hook 过的 IInterface 代理，
 * 因此 {@code IInterface.Stub.asInterface()} 依旧会走到 BlackBox 的 hook 上。
 */
public class BinderProxy extends Binder {
    private static final String TAG = "BinderProxy";

    private final IBinder base;
    private final IInterface local;

    public BinderProxy(IBinder base, IInterface local) {
        this.base = base;
        this.local = local;
    }

    /**
     * @return 被包装的原始 binder，方便调试与还原。
     */
    public IBinder getBase() {
        return base;
    }

    @Override
    public String getInterfaceDescriptor() {
        try {
            return base.getInterfaceDescriptor();
        } catch (RemoteException e) {
            return null;
        }
    }

    @Override
    public boolean pingBinder() {
        return base.pingBinder();
    }

    @Override
    public boolean isBinderAlive() {
        return base.isBinderAlive();
    }

    @Override
    public IInterface queryLocalInterface(String descriptor) {
        if (local != null) {
            return local;
        }
        return base.queryLocalInterface(descriptor);
    }

    /**
     * {@code Binder.transact()} 是 final 的，本地调用最终会走到这里；
     * 直接转发给原始 binder 执行真正的 IPC / 本地调用。
     */
    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        return base.transact(code, data, reply, flags);
    }

    @Override
    public void linkToDeath(IBinder.DeathRecipient recipient, int flags) {
        try {
            base.linkToDeath(recipient, flags);
        } catch (RemoteException e) {
            Log.w(TAG, "linkToDeath failed", e);
        }
    }

    @Override
    public boolean unlinkToDeath(IBinder.DeathRecipient recipient, int flags) {
        return base.unlinkToDeath(recipient, flags);
    }

    @Override
    public void dump(FileDescriptor fd, String[] args) {
        try {
            base.dump(fd, args);
        } catch (RemoteException e) {
            Log.w(TAG, "dump failed", e);
        }
    }

    @Override
    public void dumpAsync(FileDescriptor fd, String[] args) {
        try {
            base.dumpAsync(fd, args);
        } catch (RemoteException e) {
            Log.w(TAG, "dumpAsync failed", e);
        }
    }

    @Override
    public String toString() {
        if (base != null) {
            try {
                return base.toString();
            } catch (Throwable ignored) {
            }
        }
        return super.toString();
    }
}
