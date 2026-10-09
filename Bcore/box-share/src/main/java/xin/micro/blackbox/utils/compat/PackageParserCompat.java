package xin.micro.blackbox.utils.compat;

import static android.os.Build.VERSION_CODES.JELLY_BEAN;
import static android.os.Build.VERSION_CODES.JELLY_BEAN_MR1;
import static android.os.Build.VERSION_CODES.LOLLIPOP;
import static android.os.Build.VERSION_CODES.LOLLIPOP_MR1;
import static android.os.Build.VERSION_CODES.M;
import static android.os.Build.VERSION_CODES.N;

import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageParser;
import android.content.pm.PackageParser.Activity;
import android.content.pm.PackageParser.Package;
import android.content.pm.PackageParser.Provider;
import android.content.pm.PackageParser.Service;
import android.content.pm.ProviderInfo;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.util.DisplayMetrics;

import java.io.File;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

import mirror.RefConstructor;
import mirror.RefMethod;
import mirror.RefStaticMethod;
import mirror.android.content.pm.PackageUserState;

/**
 * @author Lody
 */

public class PackageParserCompat {

    public static final int[] GIDS = new int[]{};
    private static final int API_LEVEL = Build.VERSION.SDK_INT;
    private static final boolean USE_MODERN_PACKAGE_PARSER = API_LEVEL >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE;
    private static final int myUserId = 0;
    private static final Object sUserState = createUserState();

    @SuppressWarnings("unchecked")
    private static <T> T mirrorField(String className, String fieldName) {
        try {
            Class<?> clazz = Class.forName(className);
            Field field = clazz.getDeclaredField(fieldName);
            field.setAccessible(true);
            return (T) field.get(null);
        } catch (Throwable e) {
            return null;
        }
    }

    @SuppressWarnings("unchecked")
    private static RefConstructor<PackageParser> getCtor(String className) {
        return (RefConstructor<PackageParser>) mirrorField(className, "ctor");
    }

    @SuppressWarnings("unchecked")
    private static RefMethod<PackageParser.Package> getParsePackage(String className) {
        return (RefMethod<PackageParser.Package>) mirrorField(className, "parsePackage");
    }

    @SuppressWarnings("unchecked")
    private static RefStaticMethod<ActivityInfo> getGenerateActivityInfo(String className) {
        return (RefStaticMethod<ActivityInfo>) mirrorField(className, "generateActivityInfo");
    }

    @SuppressWarnings("unchecked")
    private static RefStaticMethod<ApplicationInfo> getGenerateApplicationInfo(String className) {
        return (RefStaticMethod<ApplicationInfo>) mirrorField(className, "generateApplicationInfo");
    }

    @SuppressWarnings("unchecked")
    private static RefStaticMethod<ProviderInfo> getGenerateProviderInfo(String className) {
        return (RefStaticMethod<ProviderInfo>) mirrorField(className, "generateProviderInfo");
    }

    @SuppressWarnings("unchecked")
    private static RefStaticMethod<ServiceInfo> getGenerateServiceInfo(String className) {
        return (RefStaticMethod<ServiceInfo>) mirrorField(className, "generateServiceInfo");
    }

    @SuppressWarnings("unchecked")
    private static RefStaticMethod<PackageInfo> getGeneratePackageInfo(String className) {
        return (RefStaticMethod<PackageInfo>) mirrorField(className, "generatePackageInfo");
    }

    @SuppressWarnings("unchecked")
    private static RefMethod<Void> getCollectCertificates(String className) {
        return (RefMethod<Void>) mirrorField(className, "collectCertificates");
    }

    private static Object createUserState() {
        if (API_LEVEL >= JELLY_BEAN_MR1) {
            try {
                if (PackageUserState.ctor != null) {
                    return PackageUserState.ctor.newInstance();
                }
                Class<?> clazz = Class.forName("android.content.pm.PackageUserState");
                return clazz.getDeclaredConstructor().newInstance();
            } catch (Throwable e) {
                e.printStackTrace();
            }
        }
        return null;
    }

    public static PackageParser createParser(File packageFile) {
        if (USE_MODERN_PACKAGE_PARSER) {
            try {
                return new PackageParser();
            } catch (Throwable e) {
                return null;
            }
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefConstructor<PackageParser> ctor = getCtor("mirror.android.content.pm.PackageParserMarshmallow");
            if (ctor != null) {
                return ctor.newInstance();
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefConstructor<PackageParser> ctor = getCtor("mirror.android.content.pm.PackageParserLollipop22");
            if (ctor != null) {
                return ctor.newInstance();
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefConstructor<PackageParser> ctor = getCtor("mirror.android.content.pm.PackageParserLollipop");
            if (ctor != null) {
                return ctor.newInstance();
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefConstructor<PackageParser> ctor = getCtor("mirror.android.content.pm.PackageParserJellyBean17");
            if (ctor != null) {
                return ctor.newInstance(packageFile.getAbsolutePath());
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefConstructor<PackageParser> ctor = getCtor("mirror.android.content.pm.PackageParserJellyBean");
            if (ctor != null) {
                return ctor.newInstance(packageFile.getAbsolutePath());
            }
        }
        return mirror.android.content.pm.PackageParser.ctor.newInstance(packageFile.getAbsolutePath());
    }

    private static Package parseModernPackage(PackageParser parser, File packageFile, int flags) throws Throwable {
        if (parser == null) {
            return null;
        }
        try {
            return parser.parsePackage(packageFile, flags);
        } catch (NoSuchMethodError ignored) {
            Method legacyParsePackage = parser.getClass().getMethod("parsePackage", File.class, String.class,
                    DisplayMetrics.class, int.class);
            return (Package) legacyParsePackage.invoke(parser, packageFile, packageFile.getAbsolutePath(),
                    new DisplayMetrics(), flags);
        }
    }

    public static Package parsePackage(PackageParser parser, File packageFile, int flags) throws Throwable {
        if (USE_MODERN_PACKAGE_PARSER) {
            return parseModernPackage(parser, packageFile, flags);
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefMethod<PackageParser.Package> parsePackage = getParsePackage("mirror.android.content.pm.PackageParserMarshmallow");
            if (parsePackage != null) {
                return parsePackage.callWithException(parser, packageFile, flags);
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefMethod<PackageParser.Package> parsePackage = getParsePackage("mirror.android.content.pm.PackageParserLollipop22");
            if (parsePackage != null) {
                return parsePackage.callWithException(parser, packageFile, flags);
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefMethod<PackageParser.Package> parsePackage = getParsePackage("mirror.android.content.pm.PackageParserLollipop");
            if (parsePackage != null) {
                return parsePackage.callWithException(parser, packageFile, flags);
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefMethod<PackageParser.Package> parsePackage = getParsePackage("mirror.android.content.pm.PackageParserJellyBean17");
            if (parsePackage != null) {
                return parsePackage.callWithException(parser, packageFile, null, new DisplayMetrics(), flags);
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefMethod<PackageParser.Package> parsePackage = getParsePackage("mirror.android.content.pm.PackageParserJellyBean");
            if (parsePackage != null) {
                return parsePackage.callWithException(parser, packageFile, null, new DisplayMetrics(), flags);
            }
        }
        return mirror.android.content.pm.PackageParser.parsePackage.callWithException(parser, packageFile, null,
                new DisplayMetrics(), flags);
    }

    public static ServiceInfo generateServiceInfo(Service service, int flags) {
        if (USE_MODERN_PACKAGE_PARSER) {
            return service == null ? null : service.info;
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefStaticMethod<ServiceInfo> method = getGenerateServiceInfo("mirror.android.content.pm.PackageParserMarshmallow");
            if (method != null) {
                return method.call(service, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefStaticMethod<ServiceInfo> method = getGenerateServiceInfo("mirror.android.content.pm.PackageParserLollipop22");
            if (method != null) {
                return method.call(service, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefStaticMethod<ServiceInfo> method = getGenerateServiceInfo("mirror.android.content.pm.PackageParserLollipop");
            if (method != null) {
                return method.call(service, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefStaticMethod<ServiceInfo> method = getGenerateServiceInfo("mirror.android.content.pm.PackageParserJellyBean17");
            if (method != null) {
                return method.call(service, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefStaticMethod<ServiceInfo> method = getGenerateServiceInfo("mirror.android.content.pm.PackageParserJellyBean");
            if (method != null) {
                return method.call(service, flags, false, 1, myUserId);
            }
        }
        return mirror.android.content.pm.PackageParser.generateServiceInfo.call(service, flags);
    }

    public static ApplicationInfo generateApplicationInfo(Package p, int flags) {
        if (USE_MODERN_PACKAGE_PARSER) {
            return p == null ? null : p.applicationInfo;
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefStaticMethod<ApplicationInfo> method = getGenerateApplicationInfo("mirror.android.content.pm.PackageParserMarshmallow");
            if (method != null) {
                return method.call(p, flags, sUserState);
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefStaticMethod<ApplicationInfo> method = getGenerateApplicationInfo("mirror.android.content.pm.PackageParserLollipop22");
            if (method != null) {
                return method.call(p, flags, sUserState);
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefStaticMethod<ApplicationInfo> method = getGenerateApplicationInfo("mirror.android.content.pm.PackageParserLollipop");
            if (method != null) {
                return method.call(p, flags, sUserState);
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefStaticMethod<ApplicationInfo> method = getGenerateApplicationInfo("mirror.android.content.pm.PackageParserJellyBean17");
            if (method != null) {
                return method.call(p, flags, sUserState);
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefStaticMethod<ApplicationInfo> method = getGenerateApplicationInfo("mirror.android.content.pm.PackageParserJellyBean");
            if (method != null) {
                return method.call(p, flags, false, 1);
            }
        }
        return mirror.android.content.pm.PackageParser.generateApplicationInfo.call(p, flags);
    }

    public static ActivityInfo generateActivityInfo(Activity activity, int flags) {
        if (USE_MODERN_PACKAGE_PARSER) {
            return activity == null ? null : activity.info;
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefStaticMethod<ActivityInfo> method = getGenerateActivityInfo("mirror.android.content.pm.PackageParserMarshmallow");
            if (method != null) {
                return method.call(activity, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefStaticMethod<ActivityInfo> method = getGenerateActivityInfo("mirror.android.content.pm.PackageParserLollipop22");
            if (method != null) {
                return method.call(activity, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefStaticMethod<ActivityInfo> method = getGenerateActivityInfo("mirror.android.content.pm.PackageParserLollipop");
            if (method != null) {
                return method.call(activity, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefStaticMethod<ActivityInfo> method = getGenerateActivityInfo("mirror.android.content.pm.PackageParserJellyBean17");
            if (method != null) {
                return method.call(activity, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefStaticMethod<ActivityInfo> method = getGenerateActivityInfo("mirror.android.content.pm.PackageParserJellyBean");
            if (method != null) {
                return method.call(activity, flags, false, 1, myUserId);
            }
        }
        return mirror.android.content.pm.PackageParser.generateActivityInfo.call(activity, flags);
    }

    public static ProviderInfo generateProviderInfo(Provider provider, int flags) {
        if (USE_MODERN_PACKAGE_PARSER) {
            return provider == null ? null : provider.info;
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefStaticMethod<ProviderInfo> method = getGenerateProviderInfo("mirror.android.content.pm.PackageParserMarshmallow");
            if (method != null) {
                return method.call(provider, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefStaticMethod<ProviderInfo> method = getGenerateProviderInfo("mirror.android.content.pm.PackageParserLollipop22");
            if (method != null) {
                return method.call(provider, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefStaticMethod<ProviderInfo> method = getGenerateProviderInfo("mirror.android.content.pm.PackageParserLollipop");
            if (method != null) {
                return method.call(provider, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefStaticMethod<ProviderInfo> method = getGenerateProviderInfo("mirror.android.content.pm.PackageParserJellyBean17");
            if (method != null) {
                return method.call(provider, flags, sUserState, myUserId);
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefStaticMethod<ProviderInfo> method = getGenerateProviderInfo("mirror.android.content.pm.PackageParserJellyBean");
            if (method != null) {
                return method.call(provider, flags, false, 1, myUserId);
            }
        }
        return mirror.android.content.pm.PackageParser.generateProviderInfo.call(provider, flags);
    }

    public static PackageInfo generatePackageInfo(Package p, int flags, long firstInstallTime, long lastUpdateTime) {
        if (USE_MODERN_PACKAGE_PARSER) {
            if (p == null) {
                return null;
            }
            PackageInfo info = new PackageInfo();
            info.packageName = p.packageName;
            info.versionCode = p.mVersionCode;
            info.versionName = p.mVersionName;
            info.applicationInfo = p.applicationInfo;
            if (p.activities != null) {
                info.activities = new ActivityInfo[p.activities.size()];
                for (int i = 0; i < p.activities.size(); i++) {
                    info.activities[i] = p.activities.get(i).info;
                }
            }
            if (p.receivers != null) {
                info.receivers = new ActivityInfo[p.receivers.size()];
                for (int i = 0; i < p.receivers.size(); i++) {
                    info.receivers[i] = p.receivers.get(i).info;
                }
            }
            if (p.services != null) {
                info.services = new ServiceInfo[p.services.size()];
                for (int i = 0; i < p.services.size(); i++) {
                    info.services[i] = p.services.get(i).info;
                }
            }
            if (p.providers != null) {
                info.providers = new ProviderInfo[p.providers.size()];
                for (int i = 0; i < p.providers.size(); i++) {
                    info.providers[i] = p.providers.get(i).info;
                }
            }
            if (p.instrumentation != null) {
                info.instrumentation = new android.content.pm.InstrumentationInfo[p.instrumentation.size()];
                for (int i = 0; i < p.instrumentation.size(); i++) {
                    info.instrumentation[i] = p.instrumentation.get(i).info;
                }
            }
            return info;
        }
        if (API_LEVEL == Build.VERSION_CODES.M) {
            RefStaticMethod<PackageInfo> method = getGeneratePackageInfo("mirror.android.content.pm.PackageParserMarshmallow");
            if (method != null) {
                return method.call(p, GIDS, flags, firstInstallTime, lastUpdateTime, null, sUserState);
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefStaticMethod<PackageInfo> method = getGeneratePackageInfo("mirror.android.content.pm.PackageParserLollipop22");
            if (method != null) {
                return method.call(p, GIDS, flags, firstInstallTime, lastUpdateTime, null, sUserState);
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefStaticMethod<PackageInfo> method = getGeneratePackageInfo("mirror.android.content.pm.PackageParserLollipop");
            if (method != null) {
                return method.call(p, GIDS, flags, firstInstallTime, lastUpdateTime, null, sUserState);
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefStaticMethod<PackageInfo> method = getGeneratePackageInfo("mirror.android.content.pm.PackageParserJellyBean17");
            if (method != null) {
                return method.call(p, GIDS, flags, firstInstallTime, lastUpdateTime, null, sUserState);
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefStaticMethod<PackageInfo> method = getGeneratePackageInfo("mirror.android.content.pm.PackageParserJellyBean");
            if (method != null) {
                return method.call(p, GIDS, flags, firstInstallTime, lastUpdateTime, null);
            }
        }
        return mirror.android.content.pm.PackageParser.generatePackageInfo.call(p, GIDS, flags, firstInstallTime,
                lastUpdateTime);
    }

    public static void collectCertificates(PackageParser parser, Package p, int flags) throws Throwable {
        if (USE_MODERN_PACKAGE_PARSER) {
            if (parser != null && p != null) {
                try {
                    parser.collectCertificates(p, flags);
                    return;
                } catch (NoSuchMethodError ignored) {
                    Method legacyCollectCertificates = parser.getClass().getMethod("collectCertificates",
                            PackageParser.Package.class, int.class);
                    legacyCollectCertificates.invoke(parser, p, flags);
                    return;
                }
            }
            return;
        }
        if (BuildCompat.isPie()) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserPie");
            if (method != null) {
                method.callWithException(p, true);
                return;
            }
        } else if (API_LEVEL >= N) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserNougat");
            if (method != null) {
                method.callWithException(p, flags);
                return;
            }
        } else if (API_LEVEL == Build.VERSION_CODES.M) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserMarshmallow");
            if (method != null) {
                method.callWithException(parser, p, flags);
                return;
            }
        } else if (API_LEVEL >= LOLLIPOP_MR1 && API_LEVEL < Build.VERSION_CODES.M) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserLollipop22");
            if (method != null) {
                method.callWithException(parser, p, flags);
                return;
            }
        } else if (API_LEVEL >= LOLLIPOP && API_LEVEL < LOLLIPOP_MR1) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserLollipop");
            if (method != null) {
                method.callWithException(parser, p, flags);
                return;
            }
        } else if (API_LEVEL >= JELLY_BEAN_MR1 && API_LEVEL < LOLLIPOP) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserJellyBean17");
            if (method != null) {
                method.callWithException(parser, p, flags);
                return;
            }
        } else if (API_LEVEL >= JELLY_BEAN && API_LEVEL < JELLY_BEAN_MR1) {
            RefMethod<Void> method = getCollectCertificates("mirror.android.content.pm.PackageParserJellyBean");
            if (method != null) {
                method.callWithException(parser, p, flags);
                return;
            }
        }
        mirror.android.content.pm.PackageParser.collectCertificates.call(parser, p, flags);
    }

}