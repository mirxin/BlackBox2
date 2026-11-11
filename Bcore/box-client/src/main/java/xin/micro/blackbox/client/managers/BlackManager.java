package xin.micro.blackbox.client.managers;

import android.os.IBinder;
import android.os.IInterface;

import java.lang.reflect.ParameterizedType;

import xin.micro.blackbox.utils.Reflector;

/**
 * Created by BlackBox on 2022/3/23.
 */
public abstract class BlackManager<Service extends IInterface> {
    public static final String TAG = "BlackManager";

    private Service mService;

    protected abstract String getServiceName();

    /**
     * 丢弃缓存的代理。
     *
     * <p>只在「缓存的 binder 一定不可用」时调用：{@link #getService()} 自己会校验
     * {@code isBinderAlive()}，但服务进程被 Cached Apps Freezer 冻结时 binder 仍然
     * "活着"，识别不出来。收到 {@code DeadObjectException} / 冻结错误后由子类清空，
     * 下一次 {@link #getService()} 会重新走 {@link ServicesMain} 解析。</p>
     */
    protected void resetService() {
        mService = null;
    }

    public Service getService() {
        if (mService != null && mService.asBinder().pingBinder() && mService.asBinder().isBinderAlive()) {
            return mService;
        }
        try {
            IBinder binder = ServicesMain.getInstance().getService(getServiceName());
            if (binder == null) {
                return null;
            }
            mService = Reflector.on(getTClass().getName() + "$Stub").method("asInterface", IBinder.class)
                    .call(binder);
            if (mService == null || mService.asBinder() == null) {
                return null;
            }
            mService.asBinder().linkToDeath(new IBinder.DeathRecipient() {
                @Override
                public void binderDied() {
                    if (mService == null || mService.asBinder() == null) {
                        return;
                    }
                    mService.asBinder().unlinkToDeath(this, 0);
                    mService = null;
                }
            }, 0);
            return mService;
        } catch (Throwable e) {
            e.printStackTrace();
            return null;
        }
    }

    private Class<Service> getTClass() {
        return (Class<Service>) ((ParameterizedType) getClass().getGenericSuperclass()).getActualTypeArguments()[0];
    }
}
