package xin.micro.blackbox.server.location;

import android.os.Parcel;
import android.util.AtomicFile;
import android.util.SparseArray;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.location.BCell;
import xin.micro.blackbox.entity.location.BLocation;
import xin.micro.blackbox.entity.location.BLocationConfig;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.utils.CloseUtils;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.Slog;

/**
 * Ported from the upstream snapshot's {@code core/system/location/BLocationManagerService} and
 * localised to BlackBox-Main.
 *
 * <p>BlackBox-Main already had the whole client-side fake-location stack
 * ({@code LocationManagerStub} + {@code FakeLocationDispatcher} + {@code FakeGpsStatus}) but no way
 * to configure it: nothing ever writes {@code DeviceConfig}, and the server's
 * {@code ServiceManager} still carried the commented-out {@code BLocationManagerService}
 * registration this class restores. The service stores a per-user/per-package (and a global) fake
 * location + cell configuration and persists it to {@link BEnvironment#getFakeLocationConf()}.</p>
 *
 * <p>Location-update streaming is not duplicated here: the client's {@code FakeLocationDispatcher}
 * already delivers updates, and the stored configuration is bridged into {@code DeviceConfig} when a
 * guest process is bound.</p>
 */
public class BLocationManagerService extends IBLocationManagerService.Stub implements ISystemService {

    public static final String TAG = "BLocationManagerService";

    private static final BLocationManagerService sService = new BLocationManagerService();

    private final SparseArray<HashMap<String, BLocationConfig>> mLocationConfigs = new SparseArray<>();
    private final BLocationConfig mGlobalConfig = new BLocationConfig();

    public static BLocationManagerService get() {
        return sService;
    }

    private BLocationConfig getOrCreateConfig(int userId, String pkg) {
        String key = pkg != null ? pkg : "";
        synchronized (mLocationConfigs) {
            HashMap<String, BLocationConfig> packages = mLocationConfigs.get(userId);
            if (packages == null) {
                packages = new HashMap<>();
                mLocationConfigs.put(userId, packages);
            }
            BLocationConfig config = packages.get(key);
            if (config == null) {
                config = new BLocationConfig();
                config.pattern = BLocationConfig.CLOSE_MODE;
                packages.put(key, config);
            }
            return config;
        }
    }

    @Override
    public int getPattern(int userId, String pkg) {
        synchronized (mLocationConfigs) {
            return getOrCreateConfig(userId, pkg).pattern;
        }
    }

    @Override
    public void setPattern(int userId, String pkg, int pattern) {
        synchronized (mLocationConfigs) {
            getOrCreateConfig(userId, pkg).pattern = pattern;
        }
        save();
    }

    @Override
    public void setLocation(int userId, String pkg, BLocation location) {
        synchronized (mLocationConfigs) {
            getOrCreateConfig(userId, pkg).location = location;
        }
        save();
    }

    @Override
    public BLocation getLocation(int userId, String pkg) {
        BLocationConfig config = getOrCreateConfig(userId, pkg);
        switch (config.pattern) {
            case BLocationConfig.OWN_MODE:
                return config.location;
            case BLocationConfig.GLOBAL_MODE:
                synchronized (mGlobalConfig) {
                    return mGlobalConfig.location;
                }
            case BLocationConfig.CLOSE_MODE:
            default:
                return null;
        }
    }

    @Override
    public void setGlobalLocation(BLocation location) {
        synchronized (mGlobalConfig) {
            mGlobalConfig.location = location;
        }
        save();
    }

    @Override
    public BLocation getGlobalLocation() {
        synchronized (mGlobalConfig) {
            return mGlobalConfig.location;
        }
    }

    @Override
    public void setCell(int userId, String pkg, BCell cell) {
        synchronized (mLocationConfigs) {
            getOrCreateConfig(userId, pkg).cell = cell;
        }
        save();
    }

    @Override
    public BCell getCell(int userId, String pkg) {
        BLocationConfig config = getOrCreateConfig(userId, pkg);
        switch (config.pattern) {
            case BLocationConfig.OWN_MODE:
                return config.cell;
            case BLocationConfig.GLOBAL_MODE:
                synchronized (mGlobalConfig) {
                    return mGlobalConfig.cell;
                }
            default:
                return null;
        }
    }

    @Override
    public void setAllCell(int userId, String pkg, List<BCell> cells) {
        synchronized (mLocationConfigs) {
            getOrCreateConfig(userId, pkg).allCell = cells;
        }
        save();
    }

    @Override
    public List<BCell> getAllCell(int userId, String pkg) {
        BLocationConfig config = getOrCreateConfig(userId, pkg);
        switch (config.pattern) {
            case BLocationConfig.OWN_MODE:
                return config.allCell;
            case BLocationConfig.GLOBAL_MODE:
                synchronized (mGlobalConfig) {
                    return mGlobalConfig.allCell;
                }
            default:
                return null;
        }
    }

    @Override
    public void setNeighboringCell(int userId, String pkg, List<BCell> cells) {
        synchronized (mLocationConfigs) {
            getOrCreateConfig(userId, pkg).neighboringCellInfo = cells;
        }
        save();
    }

    @Override
    public List<BCell> getNeighboringCell(int userId, String pkg) {
        BLocationConfig config = getOrCreateConfig(userId, pkg);
        switch (config.pattern) {
            case BLocationConfig.OWN_MODE:
                return config.neighboringCellInfo;
            case BLocationConfig.GLOBAL_MODE:
                synchronized (mGlobalConfig) {
                    return mGlobalConfig.neighboringCellInfo;
                }
            default:
                return null;
        }
    }

    @Override
    public void setGlobalCell(BCell cell) {
        synchronized (mGlobalConfig) {
            mGlobalConfig.cell = cell;
        }
        save();
    }

    @Override
    public void setGlobalAllCell(List<BCell> cells) {
        synchronized (mGlobalConfig) {
            mGlobalConfig.allCell = cells;
        }
        save();
    }

    @Override
    public void setGlobalNeighboringCell(List<BCell> cells) {
        synchronized (mGlobalConfig) {
            mGlobalConfig.neighboringCellInfo = cells;
        }
        save();
    }

    @Override
    public List<BCell> getGlobalNeighboringCell() {
        synchronized (mGlobalConfig) {
            return mGlobalConfig.neighboringCellInfo;
        }
    }

    @Override
    public void systemReady() {
        loadConfig();
    }

    // ---------------------------------------------------------------------------------------------
    // Persistence. Written with an explicit field order (rather than Parcel.writeMap) so the format
    // does not depend on how Parcel serialises boxed values across ROM versions.
    // ---------------------------------------------------------------------------------------------

    public void save() {
        synchronized (mGlobalConfig) {
            synchronized (mLocationConfigs) {
                Parcel parcel = Parcel.obtain();
                AtomicFile atomicFile = new AtomicFile(BEnvironmentX.PrivateRoot.System.Config.getFakeLocationConf());
                FileOutputStream outputStream = null;
                try {
                    mGlobalConfig.writeToParcel(parcel, 0);

                    parcel.writeInt(mLocationConfigs.size());
                    for (int i = 0; i < mLocationConfigs.size(); i++) {
                        int userId = mLocationConfigs.keyAt(i);
                        HashMap<String, BLocationConfig> packages = mLocationConfigs.valueAt(i);
                        parcel.writeInt(userId);
                        parcel.writeInt(packages.size());
                        for (Map.Entry<String, BLocationConfig> entry : packages.entrySet()) {
                            parcel.writeString(entry.getKey());
                            entry.getValue().writeToParcel(parcel, 0);
                        }
                    }
                    parcel.setDataPosition(0);
                    outputStream = atomicFile.startWrite();
                    FileUtils.writeParcelToOutput(parcel, outputStream);
                    atomicFile.finishWrite(outputStream);
                } catch (Throwable e) {
                    Slog.w(TAG, "save fake location config failed", e);
                    if (outputStream != null) {
                        atomicFile.failWrite(outputStream);
                    }
                } finally {
                    parcel.recycle();
                    CloseUtils.close(outputStream);
                }
            }
        }
    }

    public void loadConfig() {
        File conf = BEnvironmentX.PrivateRoot.System.Config.getFakeLocationConf();
        if (!conf.exists()) {
            return;
        }
        Parcel parcel = Parcel.obtain();
        InputStream inputStream = null;
        try {
            inputStream = new FileInputStream(conf);
            byte[] bytes = FileUtils.toByteArray(inputStream);
            parcel.unmarshall(bytes, 0, bytes.length);
            parcel.setDataPosition(0);

            BLocationConfig global = BLocationConfig.CREATOR.createFromParcel(parcel);
            synchronized (mGlobalConfig) {
                mGlobalConfig.pattern = global.pattern;
                mGlobalConfig.location = global.location;
                mGlobalConfig.cell = global.cell;
                mGlobalConfig.allCell = global.allCell;
                mGlobalConfig.neighboringCellInfo = global.neighboringCellInfo;
            }

            synchronized (mLocationConfigs) {
                mLocationConfigs.clear();
                int userCount = parcel.readInt();
                for (int i = 0; i < userCount; i++) {
                    int userId = parcel.readInt();
                    int packageCount = parcel.readInt();
                    HashMap<String, BLocationConfig> packages = new HashMap<>();
                    for (int j = 0; j < packageCount; j++) {
                        String pkg = parcel.readString();
                        packages.put(pkg, BLocationConfig.CREATOR.createFromParcel(parcel));
                    }
                    mLocationConfigs.put(userId, packages);
                }
            }
        } catch (Throwable e) {
            Slog.w(TAG, "bad fake location config, resetting", e);
            conf.delete();
        } finally {
            parcel.recycle();
            CloseUtils.close(inputStream);
        }
    }
}
