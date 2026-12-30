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
package xin.micro.blackbox.client.app;

import android.app.Application;
import android.app.Service;
import android.app.job.JobService;
import android.content.Context;
import android.content.pm.ServiceInfo;
import android.os.IBinder;

import mirror.android.app.ActivityManagerNative;
import mirror.android.app.ContextImpl;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.fixer.ContextFixer;

public final class ServiceFactory {

    private ServiceFactory() {
    }

    public static Service createService(ServiceInfo serviceInfo, ClassLoader classLoader,
                                        Application application, IBinder activityThread) {
        return create(serviceInfo, classLoader, application, activityThread, false, "service");
    }

    public static JobService createJobService(ServiceInfo serviceInfo, ClassLoader classLoader,
                                              Application application, IBinder activityThread) {
        return (JobService) create(serviceInfo, classLoader, application, activityThread,
                true, "JobService");
    }

    private static Service create(ServiceInfo serviceInfo, ClassLoader classLoader,
                                  Application application, IBinder activityThread,
                                  boolean jobService, String label) {
        Service service;
        try {
            service = (Service) classLoader.loadClass(serviceInfo.name).newInstance();
        } catch (Exception e) {
            throw new RuntimeException("Unable to instantiate service " + serviceInfo.name
                    + ": " + e, e);
        }
        try {
            Context context = ClientCore.getInstance().getContext().createPackageContext(
                    serviceInfo.packageName,
                    Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
            ContextImpl.setOuterContext.call(context, service);
            mirror.android.app.Service.attach.call(
                    service,
                    context,
                    BClient.mainThread(),
                    serviceInfo.name,
                    activityThread,
                    application,
                    ActivityManagerNative.getDefault.call());
            ContextFixer.fix(context);
            service.onCreate();
            if (jobService) {
                ((JobService) service).onBind(null);
            }
            return service;
        } catch (Exception e) {
            throw new RuntimeException("Unable to create " + label + " " + serviceInfo.name
                    + ": " + e, e);
        }
    }
}
