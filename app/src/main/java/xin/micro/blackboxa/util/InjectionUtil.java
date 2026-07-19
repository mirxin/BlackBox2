package xin.micro.blackboxa.util;

import xin.micro.blackboxa.data.AppsRepository;
import xin.micro.blackboxa.view.apps.AppsFactory;
import xin.micro.blackboxa.view.list.ListFactory;

public final class InjectionUtil {
    private static final InjectionUtil INSTANCE = new InjectionUtil();
    private final AppsRepository appsRepository = new AppsRepository();

    private InjectionUtil() {
    }

    public static AppsFactory getAppsFactory() {
        return new AppsFactory(INSTANCE.appsRepository);
    }

    public static ListFactory getListFactory() {
        return new ListFactory(INSTANCE.appsRepository);
    }
}
