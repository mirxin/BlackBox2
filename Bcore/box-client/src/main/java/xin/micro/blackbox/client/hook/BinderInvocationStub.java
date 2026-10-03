package xin.micro.blackbox.client.hook;

import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.RemoteException;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.io.FileDescriptor;
import java.lang.reflect.Method;
import java.util.Map;

import mirror.android.os.ServiceManager;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public abstract class BinderInvocationStub extends ClassInvocationStub implements IBinder {
    private IBinder baseBinder;
    private BinderProxy marshallingBinder;

    public BinderInvocationStub(IBinder baseBinder) {
        this.baseBinder = baseBinder;
    }

    /**
     * 返回一个真正的 android.os.Binder 外壳，用于放进 {@code ServiceManager.sCache}。
     *
     * <p>本类只 implements IBinder，不是 android.os.Binder 子类，没有 native binder
     * 指针；若把 this 直接放进 sCache，任何一次 Parcel.writeStrongBinder() 都会触发
     * “is not a Binder object / Native binder in markForBinder is null”，binder 会被
     * 序列化成 null。外壳可以安全跨进程传递，方法仍转发给原始 binder 和被 hook 的代理。
     */
    protected IBinder getMarshallingBinder() {
        if (marshallingBinder == null) {
            marshallingBinder = new BinderProxy(baseBinder, (IInterface) getProxyInvocation());
        }
        return marshallingBinder;
    }

    @Override
    protected void onBindMethod() {
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "asBinder";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return baseBinder;
            }
        });
    }

    @Nullable
    @Override
    public String getInterfaceDescriptor() throws RemoteException {
        return baseBinder.getInterfaceDescriptor();
    }

    @Override
    public boolean pingBinder() {
        return baseBinder.pingBinder();
    }

    @Override
    public boolean isBinderAlive() {
        return baseBinder.isBinderAlive();
    }

    @Nullable
    @Override
    public IInterface queryLocalInterface(@NonNull String descriptor) {
        return (IInterface) getProxyInvocation();//mProxyInvocation 
    }

    @Override
    public void dump(@NonNull FileDescriptor fd, @Nullable String[] args) throws RemoteException {
        baseBinder.dump(fd, args);
    }

    @Override
    public void dumpAsync(@NonNull FileDescriptor fd, @Nullable String[] args) throws RemoteException {
        baseBinder.dumpAsync(fd, args);
    }

    @Override
    public boolean transact(int code, @NonNull Parcel data, @Nullable Parcel reply, int flags) throws RemoteException {
        return baseBinder.transact(code, data, reply, flags);
    }

    @Override
    public void linkToDeath(@NonNull DeathRecipient recipient, int flags) throws RemoteException {
        baseBinder.linkToDeath(recipient, flags);
    }

    @Override
    public boolean unlinkToDeath(@NonNull DeathRecipient recipient, int flags) {
        return baseBinder.unlinkToDeath(recipient, flags);
    }


    protected void replaceSystemService(String name) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, getMarshallingBinder());
    }
    protected void replaceSystemService(String name,IBinder binder) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, binder);
    }
}
