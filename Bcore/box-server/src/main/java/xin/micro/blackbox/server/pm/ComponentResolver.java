package xin.micro.blackbox.server.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.util.ArrayMap;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.utils.Slog;

import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;

/**
 * Created by Milk on 4/14/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ComponentResolver {
    public static final String TAG = "ComponentResolver";

    private final Object lock = new Object();

    /**
     * All available activities, for your resolving pleasure.
     */
    private final ActivityIntentResolver activities = new ActivityIntentResolver();

    /**
     * All available providers, for your resolving pleasure.
     */
    private final ProviderIntentResolver providers = new ProviderIntentResolver();

    /**
     * All available receivers, for your resolving pleasure.
     */
    private final ActivityIntentResolver receivers = new ActivityIntentResolver();

    /**
     * All available services, for your resolving pleasure.
     */
    private final ServiceIntentResolver services = new ServiceIntentResolver();
    /**
     * Mapping from provider authority [first directory in content URI codePath) to provider.
     */
    private final ArrayMap<String, BPackage.Provider> providersByAuthority = new ArrayMap<>();

    public ComponentResolver() {
    }

    void addAllComponents(BPackage pkg) {
        final ArrayList<BPackage.ActivityIntentInfo> newIntents = new ArrayList<>();
        synchronized (lock) {
            addActivitiesLocked(pkg, newIntents);
            addServicesLocked(pkg);
            addProvidersLocked(pkg);
            addReceiversLocked(pkg);
        }
    }

    void removeAllComponents(BPackage pkg) {
        synchronized (lock) {
            removeAllComponentsLocked(pkg);
        }
    }

    private void removeAllComponentsLocked(BPackage pkg) {
        int componentSize;
        int i;

        componentSize = pkg.activities.size();
        for (i = 0; i < componentSize; i++) {
            BPackage.Activity a = pkg.activities.get(i);
            activities.removeActivity(a, "activity");
        }
        componentSize = pkg.providers.size();
        for (i = 0; i < componentSize; i++) {
            BPackage.Provider p = pkg.providers.get(i);
            providers.removeProvider(p);
            if (p.info.authority == null) {
                // Another content provider with this authority existed when this app was
                // installed, so this authority is null. Ignore it as we don't have to
                // unregister the provider.
                continue;
            }
            String[] names = p.info.authority.split(";");
            for (int j = 0; j < names.length; j++) {
                if (providersByAuthority.get(names[j]) == p) {
                    providersByAuthority.remove(names[j]);
                }
            }
        }

        componentSize = pkg.receivers.size();
        for (i = 0; i < componentSize; i++) {
            BPackage.Activity a = pkg.receivers.get(i);
            receivers.removeActivity(a, "receiver");
        }

        componentSize = pkg.services.size();
        for (i = 0; i < componentSize; i++) {
            BPackage.Service s = pkg.services.get(i);
            services.removeService(s);
        }
    }

    private void addActivitiesLocked(BPackage pkg,
                                     List<BPackage.ActivityIntentInfo> newIntents) {
        final int activitiesSize = pkg.activities.size();
        for (int i = 0; i < activitiesSize; i++) {
            BPackage.Activity a = pkg.activities.get(i);
            a.info.processName =
                    BPackageManagerService.fixProcessName(pkg.applicationInfo.processName, a.info.processName);
            activities.addActivity(a, "activity", newIntents);
        }
    }

    private void addProvidersLocked(BPackage pkg) {
        final int providersSize = pkg.providers.size();
        for (int i = 0; i < providersSize; i++) {
            BPackage.Provider p = pkg.providers.get(i);
            p.info.processName = BPackageManagerService.fixProcessName(pkg.applicationInfo.processName,
                    p.info.processName);
            providers.addProvider(p);
            if (p.info.authority != null) {
                String[] names = p.info.authority.split(";");
                p.info.authority = null;
                for (String name : names) {
                    if (!providersByAuthority.containsKey(name)) {
                        providersByAuthority.put(name, p);
                        if (p.info.authority == null) {
                            p.info.authority = name;
                        } else {
                            p.info.authority = p.info.authority + ";" + name;
                        }
                    } else {
                        // 该 authority 已被别的包占用：保留先注册的那个，跳过这里的 name。
                        Slog.w(TAG, "Skipping provider name " + name
                                + " (in package " + pkg.applicationInfo.packageName + ")"
                                + ": name already used by "
                                + packageNameOf(providersByAuthority.get(name)));
                    }
                }
            }
        }
    }

    private static String packageNameOf(BPackage.Provider provider) {
        if (provider == null || provider.getComponentName() == null) {
            return "?";
        }
        return provider.getComponentName().getPackageName();
    }

    private void addReceiversLocked(BPackage pkg) {
        final int receiversSize = pkg.receivers.size();
        for (int i = 0; i < receiversSize; i++) {
            BPackage.Activity a = pkg.receivers.get(i);
            a.info.processName = BPackageManagerService.fixProcessName(pkg.applicationInfo.processName,
                    a.info.processName);
            receivers.addActivity(a, "receiver", null);
        }
    }

    private void addServicesLocked(BPackage pkg) {
        final int servicesSize = pkg.services.size();
        for (int i = 0; i < servicesSize; i++) {
            BPackage.Service s = pkg.services.get(i);
            s.info.processName = BPackageManagerService.fixProcessName(pkg.applicationInfo.processName,
                    s.info.processName);
            services.addService(s);
        }
    }


    /**
     * Returns the given activity
     */
    BPackage.Activity getActivity(ComponentName component) {
        synchronized (lock) {
            return activities.activities.get(component);
        }
    }

    /**
     * Returns the given provider
     */
    BPackage.Provider getProvider(ComponentName component) {
        synchronized (lock) {
            return providers.providers.get(component);
        }
    }

    /**
     * Returns the given receiver
     */
    BPackage.Activity getReceiver(ComponentName component) {
        synchronized (lock) {
            return receivers.activities.get(component);
        }
    }

    /**
     * Returns the given service
     */
    BPackage.Service getService(ComponentName component) {
        synchronized (lock) {
            return services.services.get(component);
        }
    }

    List<ResolveInfo> queryActivities(Intent intent, String resolvedType, long flags, int userId) {
        synchronized (lock) {
            return activities.queryIntent(intent, resolvedType, flags, userId);
        }
    }

    List<ResolveInfo> queryActivities(Intent intent, String resolvedType, long flags,
                                      List<BPackage.Activity> activities, int userId) {
        synchronized (lock) {
            return this.activities.queryIntentForPackage(
                    intent, resolvedType, flags, activities, userId);
        }
    }

    List<ResolveInfo> queryProviders(Intent intent, String resolvedType, long flags, int userId) {
        synchronized (lock) {
            return providers.queryIntent(intent, resolvedType, flags, userId);
        }
    }

    List<ResolveInfo> queryProviders(Intent intent, String resolvedType, long flags,
                                     List<BPackage.Provider> providers, int userId) {
        synchronized (lock) {
            return this.providers.queryIntentForPackage(intent, resolvedType, flags, providers, userId);
        }
    }

    List<ProviderInfo> queryProviders(String processName, String metaDataKey, long flags,
                                      int userId) {
        List<ProviderInfo> providerList = new ArrayList<>();
        synchronized (lock) {
            for (int i = providers.providers.size() - 1; i >= 0; --i) {
                final BPackage.Provider p = providers.providers.valueAt(i);
                final BPackageSettings ps = (BPackageSettings) p.owner.extras;
                if (ps == null) {
                    continue;
                }
                if (p.info.authority == null) {
                    continue;
                }
                if (processName != null && (!p.info.processName.equals(processName))) {
                    continue;
                }
                // See PM.queryContentProviders()'s javadoc for why we have the metaData parameter.
                if (metaDataKey != null
                        && (p.metaData == null || !p.metaData.containsKey(metaDataKey))) {
                    continue;
                }
                final ProviderInfo info = PackageManagerCompat.generateProviderInfo(p, flags, ps.readUserState(userId), userId);
                if (info == null) {
                    continue;
                }
//                if (providerList == null) {
//                    providerList = new ArrayList<>(i + 1);
//                }
                providerList.add(info);
            }
        }
        return providerList;
    }

    ProviderInfo queryProvider(String authority, long flags, int userId) {
        synchronized (lock) {
            final BPackage.Provider p = providersByAuthority.get(authority);
            if (p == null) {
                return null;
            }
            BPackageSettings ps = p.owner.extras;
            return PackageManagerCompat.generateProviderInfo(p, flags, ps.readUserState(userId), userId);
        }
    }

    List<ResolveInfo> queryReceivers(Intent intent, String resolvedType, long flags, int userId) {
        synchronized (lock) {
            return receivers.queryIntent(intent, resolvedType, flags, userId);
        }
    }

    List<ResolveInfo> queryReceivers(Intent intent, String resolvedType, long flags,
                                     List<BPackage.Activity> receivers, int userId) {
        synchronized (lock) {
            return this.receivers.queryIntentForPackage(intent, resolvedType, flags, receivers, userId);
        }
    }

    List<ResolveInfo> queryServices(Intent intent, String resolvedType, long flags, int userId) {
        synchronized (lock) {
            return services.queryIntent(intent, resolvedType, flags, userId);
        }
    }

    List<ResolveInfo> queryServices(Intent intent, String resolvedType, long flags,
                                    List<BPackage.Service> services, int userId) {
        synchronized (lock) {
            return this.services.queryIntentForPackage(intent, resolvedType, flags, services, userId);
        }
    }


    private static final class ServiceIntentResolver extends IntentResolver<BPackage.ServiceIntentInfo, ResolveInfo> {

        @Override
        public List<ResolveInfo> queryIntent(Intent intent, String resolvedType,boolean defaultOnly, int userId) {
            flags = defaultOnly ? PackageManager.MATCH_DEFAULT_ONLY : 0;
            return super.queryIntent(intent, resolvedType, defaultOnly, userId);
        }

        List<ResolveInfo> queryIntent(Intent intent, String resolvedType, long flags,int userId) {
            this.flags = flags;
            return super.queryIntent(intent, resolvedType,
                    (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0,
                    userId);
        }

        List<ResolveInfo> queryIntentForPackage(Intent intent, String resolvedType,
                                                long flags, List<BPackage.Service> packageServices, int userId) {
            if (packageServices == null) {
                return null;
            }
            this.flags = flags;
            final boolean defaultOnly = (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0;
            final int servicesSize = packageServices.size();
            ArrayList<BPackage.ServiceIntentInfo[]> listCut = new ArrayList<>(servicesSize);

            ArrayList<BPackage.ServiceIntentInfo> intentFilters;
            for (int i = 0; i < servicesSize; ++i) {
                intentFilters = packageServices.get(i).intents;
                if (intentFilters != null && intentFilters.size() > 0) {
                    BPackage.ServiceIntentInfo[] array =
                            new BPackage.ServiceIntentInfo[intentFilters.size()];
                    intentFilters.toArray(array);
                    listCut.add(array);
                }
            }
            return super.queryIntentFromList(intent, resolvedType, defaultOnly, listCut, userId);
        }

        void addService(BPackage.Service s) {
            services.put(s.getComponentName(), s);
            final int intentsSize = s.intents.size();
            int j;
            for (j = 0; j < intentsSize; j++) {
                BPackage.ServiceIntentInfo intent = s.intents.get(j);
                addFilter(intent);
            }
        }

        void removeService(BPackage.Service s) {
            services.remove(s.getComponentName());
            final int intentsSize = s.intents.size();
            int j;
            for (j = 0; j < intentsSize; j++) {
                BPackage.ServiceIntentInfo intent = s.intents.get(j);
                removeFilter(intent);
            }
        }

        @Override
        protected boolean isPackageForFilter(String packageName,
                                             BPackage.ServiceIntentInfo info) {
            return packageName.equals(info.service.owner.packageName);
        }

        @Override
        protected BPackage.ServiceIntentInfo[] newArray(int size) {
            return new BPackage.ServiceIntentInfo[size];
        }

        @Override
        protected ResolveInfo newResult(BPackage.ServiceIntentInfo filter, int match, int userId) {
            final BPackage.ServiceIntentInfo info = (BPackage.ServiceIntentInfo) filter;
            final BPackage.Service service = info.service;
            BPackageSettings ps = (BPackageSettings) service.owner.extras;
            if (ps == null) {
                return null;
            }
            ServiceInfo si = PackageManagerCompat.generateServiceInfo(service, flags, ps.readUserState(userId), userId);

            final ResolveInfo res = new ResolveInfo();
            res.serviceInfo = si;
            if ((flags & PackageManager.GET_RESOLVED_FILTER) != 0) {
                res.filter = filter.intentFilter;
            }
            res.priority = info.intentFilter.getPriority();
            res.preferredOrder = service.owner.preferredOrder;
            res.match = match;
            res.isDefault = info.hasDefault;
            res.labelRes = info.labelRes;
            res.nonLocalizedLabel = info.nonLocalizedLabel;
            res.icon = info.icon;
            return res;
        }

        // Keys are String (activity class name), values are Activity.
        private final ArrayMap<ComponentName, BPackage.Service> services = new ArrayMap<>();
        private long flags;
    }


    private static final class ActivityIntentResolver extends IntentResolver<BPackage.ActivityIntentInfo, ResolveInfo> {

        @Override
        public List<ResolveInfo> queryIntent(Intent intent, String resolvedType,
                                             boolean defaultOnly, int userId) {
            flags = (defaultOnly ? PackageManager.MATCH_DEFAULT_ONLY : 0);
            return super.queryIntent(intent, resolvedType, defaultOnly, userId);
        }

        List<ResolveInfo> queryIntent(Intent intent, String resolvedType, long flags,
                                      int userId) {
            this.flags = flags;
            return super.queryIntent(intent, resolvedType,
                    (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0,
                    userId);
        }

        List<ResolveInfo> queryIntentForPackage(Intent intent, String resolvedType,
                                                long flags, List<BPackage.Activity> packageActivities, int userId) {
            if (packageActivities == null) {
                return null;
            }
            this.flags = flags;
            final boolean defaultOnly = (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0;
            final int activitiesSize = packageActivities.size();
            ArrayList<BPackage.ActivityIntentInfo[]> listCut = new ArrayList<>(activitiesSize);

            ArrayList<BPackage.ActivityIntentInfo> intentFilters;
            for (int i = 0; i < activitiesSize; ++i) {
                intentFilters = packageActivities.get(i).intents;
                if (intentFilters != null && intentFilters.size() > 0) {
                    BPackage.ActivityIntentInfo[] array =
                            new BPackage.ActivityIntentInfo[intentFilters.size()];
                    intentFilters.toArray(array);
                    listCut.add(array);
                }
            }
            return super.queryIntentFromList(intent, resolvedType, defaultOnly, listCut, userId);
        }

        private void addActivity(BPackage.Activity a, String type,
                                 List<BPackage.ActivityIntentInfo> newIntents) {
            activities.put(a.getComponentName(), a);
            final int intentsSize = a.intents.size();
            for (int j = 0; j < intentsSize; j++) {
                BPackage.ActivityIntentInfo intent = a.intents.get(j);
                if (newIntents != null && "activity".equals(type)) {
                    newIntents.add(intent);
                    addFilter(intent);
                }
            }
        }

        private void removeActivity(BPackage.Activity a, String type) {
            activities.remove(a.getComponentName());
            final int intentsSize = a.intents.size();
            for (int j = 0; j < intentsSize; j++) {
                BPackage.ActivityIntentInfo intent = a.intents.get(j);
                removeFilter(intent);
            }
        }

        @Override
        protected boolean isPackageForFilter(String packageName,
                                             BPackage.ActivityIntentInfo info) {
            return packageName.equals(info.activity.owner.packageName);
        }

        @Override
        protected BPackage.ActivityIntentInfo[] newArray(int size) {
            return new BPackage.ActivityIntentInfo[size];
        }

        @Override
        protected ResolveInfo newResult(BPackage.ActivityIntentInfo info, int match, int userId) {
            final BPackage.Activity activity = info.activity;
            BPackageSettings ps = (BPackageSettings) activity.owner.extras;
            if (ps == null) {
                return null;
            }
            ActivityInfo ai =
                    PackageManagerCompat.generateActivityInfo(activity, flags, ps.readUserState(userId), userId);

            final ResolveInfo res = new ResolveInfo();
            res.activityInfo = ai;
            if ((flags & PackageManager.GET_RESOLVED_FILTER) != 0) {
                res.filter = info.intentFilter;
            }
            res.priority = info.intentFilter.getPriority();
            res.preferredOrder = activity.owner.preferredOrder;
            //System.out.println("Result: " + res.activityInfo.className +
            //                   " = " + res.priority);
            res.match = match;
            res.isDefault = info.hasDefault;
            res.labelRes = info.labelRes;
            res.nonLocalizedLabel = info.nonLocalizedLabel;
            res.icon = info.icon;
            return res;
        }

        // Keys are String (activity class name), values are Activity.
        private final ArrayMap<ComponentName, BPackage.Activity> activities =
                new ArrayMap<>();
        private long flags;
    }

    private static final class ProviderIntentResolver
            extends IntentResolver<BPackage.ProviderIntentInfo, ResolveInfo> {
        @Override
        public List<ResolveInfo> queryIntent(Intent intent, String resolvedType,
                                             boolean defaultOnly, int userId) {
            flags = defaultOnly ? PackageManager.MATCH_DEFAULT_ONLY : 0;
            return super.queryIntent(intent, resolvedType, defaultOnly, userId);
        }

        List<ResolveInfo> queryIntent(Intent intent, String resolvedType, long flags,
                                      int userId) {
            this.flags = flags;
            return super.queryIntent(intent, resolvedType,
                    (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0,
                    userId);
        }

        List<ResolveInfo> queryIntentForPackage(Intent intent, String resolvedType,
                                                long flags, List<BPackage.Provider> packageProviders, int userId) {
            if (packageProviders == null) {
                return null;
            }
            this.flags = flags;
            final boolean defaultOnly = (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0;
            final int providersSize = packageProviders.size();
            ArrayList<BPackage.ProviderIntentInfo[]> listCut = new ArrayList<>(providersSize);

            ArrayList<BPackage.ProviderIntentInfo> intentFilters;
            for (int i = 0; i < providersSize; ++i) {
                intentFilters = packageProviders.get(i).intents;
                if (intentFilters != null && intentFilters.size() > 0) {
                    BPackage.ProviderIntentInfo[] array =
                            new BPackage.ProviderIntentInfo[intentFilters.size()];
                    intentFilters.toArray(array);
                    listCut.add(array);
                }
            }
            return super.queryIntentFromList(intent, resolvedType, defaultOnly, listCut, userId);
        }

        void addProvider(BPackage.Provider p) {
            providers.put(p.getComponentName(), p);
            final int intentsSize = p.intents.size();
            int j;
            for (j = 0; j < intentsSize; j++) {
                BPackage.ProviderIntentInfo intent = p.intents.get(j);
                addFilter(intent);
            }
        }

        void removeProvider(BPackage.Provider p) {
            providers.remove(p.getComponentName());
            final int intentsSize = p.intents.size();
            int j;
            for (j = 0; j < intentsSize; j++) {
                BPackage.ProviderIntentInfo intent = p.intents.get(j);
                removeFilter(intent);
            }
        }

        @Override
        protected boolean allowFilterResult(
                BPackage.ProviderIntentInfo filter, List<ResolveInfo> dest) {
            ProviderInfo filterPi = filter.provider.info;
            for (int i = dest.size() - 1; i >= 0; i--) {
                ProviderInfo destPi = dest.get(i).providerInfo;
                if (destPi.name.equals(filterPi.name)
                        && destPi.packageName.equals(filterPi.packageName)) {
                    return false;
                }
            }
            return true;
        }

        @Override
        protected BPackage.ProviderIntentInfo[] newArray(int size) {
            return new BPackage.ProviderIntentInfo[size];
        }

        @Override
        protected boolean isPackageForFilter(String packageName,
                                             BPackage.ProviderIntentInfo info) {
            return packageName.equals(info.provider.owner.packageName);
        }

        @Override
        protected ResolveInfo newResult(BPackage.ProviderIntentInfo filter, int match, int userId) {
            final BPackage.ProviderIntentInfo info = filter;
            final BPackage.Provider provider = info.provider;
            BPackageSettings ps = (BPackageSettings) provider.owner.extras;
            if (ps == null) {
                return null;
            }

            ProviderInfo pi = PackageManagerCompat.generateProviderInfo(provider, flags, ps.readUserState(userId), userId);
            final ResolveInfo res = new ResolveInfo();
            res.providerInfo = pi;
            if ((flags & PackageManager.GET_RESOLVED_FILTER) != 0) {
                res.filter = filter.intentFilter;
            }
            res.priority = info.intentFilter.getPriority();
            res.preferredOrder = provider.owner.preferredOrder;
            res.match = match;
            res.isDefault = info.hasDefault;
            res.labelRes = info.labelRes;
            res.nonLocalizedLabel = info.nonLocalizedLabel;
            res.icon = info.icon;
            return res;
        }

        private final ArrayMap<ComponentName, BPackage.Provider> providers = new ArrayMap<>();
        private long flags;
    }
}
