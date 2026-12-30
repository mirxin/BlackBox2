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
package xin.micro.blackbox.server.location;

import android.util.SparseArray;

import java.io.File;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.location.BCell;
import xin.micro.blackbox.entity.location.BLocation;
import xin.micro.blackbox.entity.location.BLocationConfig;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ParcelFileUtils;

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

    private static final BLocationManagerService service = new BLocationManagerService();

    private final SparseArray<HashMap<String, BLocationConfig>> locationConfigs = new SparseArray<>();
    private final BLocationConfig globalConfig = new BLocationConfig();

    public static BLocationManagerService get() {
        return service;
    }

    private BLocationConfig getOrCreateConfig(int userId, String pkg) {
        String key = pkg != null ? pkg : "";
        synchronized (locationConfigs) {
            HashMap<String, BLocationConfig> packages = locationConfigs.get(userId);
            if (packages == null) {
                packages = new HashMap<>();
                locationConfigs.put(userId, packages);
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

    /**
     * 七处 getter 共用的取值规则：本包配置 → 全局配置（{@code GLOBAL_MODE}）→ null。
     */
    private <T> T readConfig(int userId, String pkg, ConfigValue<T> own) {
        BLocationConfig config = getOrCreateConfig(userId, pkg);
        switch (config.pattern) {
            case BLocationConfig.OWN_MODE:
                return own.get(config);
            case BLocationConfig.GLOBAL_MODE:
                synchronized (globalConfig) {
                    return own.get(globalConfig);
                }
            case BLocationConfig.CLOSE_MODE:
            default:
                return null;
        }
    }

    @Override
    public int getPattern(int userId, String pkg) {
        return getOrCreateConfig(userId, pkg).pattern;
    }

    @Override
    public void setPattern(int userId, String pkg, int pattern) {
        synchronized (locationConfigs) {
            getOrCreateConfig(userId, pkg).pattern = pattern;
        }
        save();
    }

    @Override
    public void setLocation(int userId, String pkg, BLocation location) {
        synchronized (locationConfigs) {
            getOrCreateConfig(userId, pkg).location = location;
        }
        save();
    }

    @Override
    public BLocation getLocation(int userId, String pkg) {
        return readConfig(userId, pkg, config -> config.location);
    }

    @Override
    public BLocation getGlobalLocation() {
        synchronized (globalConfig) {
            return globalConfig.location;
        }
    }

    @Override
    public void setGlobalLocation(BLocation location) {
        synchronized (globalConfig) {
            globalConfig.location = location;
        }
        save();
    }

    @Override
    public void setCell(int userId, String pkg, BCell cell) {
        synchronized (locationConfigs) {
            getOrCreateConfig(userId, pkg).cell = cell;
        }
        save();
    }

    @Override
    public BCell getCell(int userId, String pkg) {
        return readConfig(userId, pkg, config -> config.cell);
    }

    @Override
    public void setAllCell(int userId, String pkg, List<BCell> cells) {
        synchronized (locationConfigs) {
            getOrCreateConfig(userId, pkg).allCell = cells;
        }
        save();
    }

    @Override
    public List<BCell> getAllCell(int userId, String pkg) {
        return readConfig(userId, pkg, config -> config.allCell);
    }

    @Override
    public void setNeighboringCell(int userId, String pkg, List<BCell> cells) {
        synchronized (locationConfigs) {
            getOrCreateConfig(userId, pkg).neighboringCellInfo = cells;
        }
        save();
    }

    @Override
    public List<BCell> getNeighboringCell(int userId, String pkg) {
        return readConfig(userId, pkg, config -> config.neighboringCellInfo);
    }

    @Override
    public void setGlobalCell(BCell cell) {
        synchronized (globalConfig) {
            globalConfig.cell = cell;
        }
        save();
    }

    @Override
    public void setGlobalAllCell(List<BCell> cells) {
        synchronized (globalConfig) {
            globalConfig.allCell = cells;
        }
        save();
    }

    @Override
    public List<BCell> getGlobalNeighboringCell() {
        synchronized (globalConfig) {
            return globalConfig.neighboringCellInfo;
        }
    }

    @Override
    public void setGlobalNeighboringCell(List<BCell> cells) {
        synchronized (globalConfig) {
            globalConfig.neighboringCellInfo = cells;
        }
        save();
    }

    @Override
    public void systemReady() {
        loadConfig();
    }

    public void save() {
        synchronized (globalConfig) {
            synchronized (locationConfigs) {
                ParcelFileUtils.writeAtomically(
                        BEnvironmentX.PrivateRoot.System.Config.getFakeLocationConf(),
                        this::writeConfig);
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Persistence. Written with an explicit field order (rather than Parcel.writeMap) so the format
    // does not depend on how Parcel serialises boxed values across ROM versions.
    // ---------------------------------------------------------------------------------------------

    private void writeConfig(android.os.Parcel parcel) {
        globalConfig.writeToParcel(parcel, 0);
        parcel.writeInt(locationConfigs.size());
        for (int i = 0; i < locationConfigs.size(); i++) {
            int userId = locationConfigs.keyAt(i);
            HashMap<String, BLocationConfig> packages = locationConfigs.valueAt(i);
            parcel.writeInt(userId);
            parcel.writeInt(packages.size());
            for (Map.Entry<String, BLocationConfig> entry : packages.entrySet()) {
                parcel.writeString(entry.getKey());
                entry.getValue().writeToParcel(parcel, 0);
            }
        }
    }

    public void loadConfig() {
        File conf = BEnvironmentX.PrivateRoot.System.Config.getFakeLocationConf();
        if (!conf.exists()) {
            return;
        }
        if (!ParcelFileUtils.read(conf, this::readConfig)) {
            // 配置损坏（旧版本格式/写到一半）：删掉，让下一次 save() 重新生成。
            conf.delete();
        }
    }

    private void readConfig(android.os.Parcel parcel) {
        BLocationConfig global = BLocationConfig.CREATOR.createFromParcel(parcel);
        synchronized (globalConfig) {
            globalConfig.pattern = global.pattern;
            globalConfig.location = global.location;
            globalConfig.cell = global.cell;
            globalConfig.allCell = global.allCell;
            globalConfig.neighboringCellInfo = global.neighboringCellInfo;
        }

        synchronized (locationConfigs) {
            locationConfigs.clear();
            int userCount = parcel.readInt();
            for (int i = 0; i < userCount; i++) {
                int userId = parcel.readInt();
                int packageCount = parcel.readInt();
                HashMap<String, BLocationConfig> packages = new HashMap<>();
                for (int j = 0; j < packageCount; j++) {
                    String pkg = parcel.readString();
                    packages.put(pkg, BLocationConfig.CREATOR.createFromParcel(parcel));
                }
                locationConfigs.put(userId, packages);
            }
        }
    }

    /**
     * 从一份 {@link BLocationConfig} 里取字段。用自建接口而不是 {@code java.util.function.Function}：
     * 后者的 minSdk 是 24，本模块 minSdk 23 且没有开 core library desugaring。
     */
    private interface ConfigValue<T> {
        T get(BLocationConfig config);
    }
}
