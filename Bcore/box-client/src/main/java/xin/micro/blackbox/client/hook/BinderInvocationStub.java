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

    public BinderInvocationStub(IBinder baseBinder) {
        this.baseBinder = baseBinder;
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
        services.put(name, this);
    }
    protected void replaceSystemService(String name,IBinder binder) {
        Map<String, IBinder> services = ServiceManager.sCache.get();
        services.put(name, binder);
    }
}
