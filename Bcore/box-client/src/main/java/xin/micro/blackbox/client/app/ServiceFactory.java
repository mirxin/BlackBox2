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
