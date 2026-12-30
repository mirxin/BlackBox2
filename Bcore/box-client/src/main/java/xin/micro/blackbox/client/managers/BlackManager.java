/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.managers;

import android.os.IBinder;
import android.os.IInterface;
import android.util.Log;

import java.lang.reflect.ParameterizedType;

import xin.micro.blackbox.utils.Reflector;

public abstract class BlackManager<Service extends IInterface> {
    public static final String TAG = "BlackManager";

    private Service service;

    protected abstract String getServiceName();

    protected interface RemoteCall<S, T> {
        T call(S service) throws Exception;
    }

    protected interface VoidCall<S> {
        void call(S service) throws Exception;
    }

    /** Drop the cached proxy so the next getService() re-resolves it. */
    protected void resetService() {
        service = null;
    }

    public Service getService() {
        if (service != null && service.asBinder().pingBinder() && service.asBinder().isBinderAlive()) {
            return service;
        }
        try {
            IBinder binder = ServicesMain.getInstance().getService(getServiceName());
            if (binder == null) {
                return null;
            }
            service = Reflector.on(getTClass().getName() + "$Stub").method("asInterface", IBinder.class)
                    .call(binder);
            if (service == null || service.asBinder() == null) {
                return null;
            }
            service.asBinder().linkToDeath(new IBinder.DeathRecipient() {
                @Override
                public void binderDied() {
                    if (service == null || service.asBinder() == null) {
                        return;
                    }
                    service.asBinder().unlinkToDeath(this, 0);
                    service = null;
                }
            }, 0);
            onServiceResolved(service);
            return service;
        } catch (Throwable e) {
            Log.w(TAG, "unable to resolve " + getServiceName(), e);
            return null;
        }
    }

    protected void onServiceResolved(Service service) {
    }

    protected <T> T call(RemoteCall<Service, T> action, T fallback) {
        return execute(action, fallback, false);
    }

    protected <T> T callRetry(RemoteCall<Service, T> action, T fallback) {
        return execute(action, fallback, true);
    }

    protected void run(VoidCall<Service> action) {
        execute(s -> {
            action.call(s);
            return null;
        }, null, false);
    }

    protected void runRetry(VoidCall<Service> action) {
        execute(s -> {
            action.call(s);
            return null;
        }, null, true);
    }

    private <T> T execute(RemoteCall<Service, T> action, T fallback, boolean retry) {
        Service service = getService();
        if (service == null) {
            return fallback;
        }
        try {
            return action.call(service);
        } catch (Exception e) {
            Log.w(TAG, getServiceName() + " call failed", e);
            onRemoteException(e);
            if (!retry) {
                return fallback;
            }
        }
        service = getService();
        if (service == null) {
            return fallback;
        }
        try {
            return action.call(service);
        } catch (Exception e) {
            Log.w(TAG, getServiceName() + " retry failed", e);
            onRemoteException(e);
            return fallback;
        }
    }

    /** Called after a failed call; subclasses may also drop the ServicesMain cache. */
    protected void onRemoteException(Exception e) {
        resetService();
    }

    private Class<Service> getTClass() {
        return (Class<Service>) ((ParameterizedType) getClass().getGenericSuperclass()).getActualTypeArguments()[0];
    }
}
