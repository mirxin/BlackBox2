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

import android.util.Log;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.entity.location.BCell;
import xin.micro.blackbox.entity.location.BLocation;
import xin.micro.blackbox.entity.location.BLocationConfig;
import xin.micro.blackbox.server.location.IBLocationManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BLocationManager extends BlackManager<IBLocationManagerService> {

    public static final int CLOSE_MODE = BLocationConfig.CLOSE_MODE;
    public static final int GLOBAL_MODE = BLocationConfig.GLOBAL_MODE;
    public static final int OWN_MODE = BLocationConfig.OWN_MODE;
    private static final BLocationManager instance = new BLocationManager();

    public static BLocationManager get() {
        return instance;
    }

    public static boolean isFakeLocationEnable() {
        return get().getPattern(BClient.getUserId(), BClient.getVPackageName()) != CLOSE_MODE;
    }

    public static void disableFakeLocation(int userId, String pkg) {
        get().setPattern(userId, pkg, CLOSE_MODE);
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.LOCATION_MANAGER;
    }

    public void setPattern(int userId, String pkg, int pattern) {
        run(s -> s.setPattern(userId, pkg, pattern));
    }

    public int getPattern(int userId, String pkg) {
        return call(s -> s.getPattern(userId, pkg), CLOSE_MODE);
    }

    public void setLocation(int userId, String pkg, BLocation location) {
        run(s -> s.setLocation(userId, pkg, location));
    }

    public BLocation getLocation(int userId, String pkg) {
        return call(s -> s.getLocation(userId, pkg), null);
    }

    public BLocation getGlobalLocation() {
        return call(s -> s.getGlobalLocation(), null);
    }

    public void setGlobalLocation(BLocation location) {
        run(s -> s.setGlobalLocation(location));
    }

    public void setCell(int userId, String pkg, BCell cell) {
        run(s -> s.setCell(userId, pkg, cell));
    }

    public BCell getCell(int userId, String pkg) {
        return call(s -> s.getCell(userId, pkg), null);
    }

    public void setAllCell(int userId, String pkg, List<BCell> cells) {
        run(s -> s.setAllCell(userId, pkg, cells));
    }

    public List<BCell> getAllCell(int userId, String pkg) {
        List<BCell> cells = call(s -> s.getAllCell(userId, pkg), null);
        return cells != null ? cells : new ArrayList<>();
    }

    public void setNeighboringCell(int userId, String pkg, List<BCell> cells) {
        run(s -> s.setNeighboringCell(userId, pkg, cells));
    }

    public List<BCell> getNeighboringCell(int userId, String pkg) {
        List<BCell> cells = call(s -> s.getNeighboringCell(userId, pkg), null);
        return cells != null ? cells : new ArrayList<>();
    }

    public void applyToDeviceConfig(String pkg, int userId) {
        DeviceConfig config = DeviceConfig.get();
        try {
            if (getPattern(userId, pkg) == CLOSE_MODE) {
                config.fakeLocationEnabled = false;
                return;
            }
            BLocation location = getLocation(userId, pkg);
            if (location != null) {
                config.latitude = location.latitude;
                config.longitude = location.longitude;
                config.fakeLocationEnabled = true;
            } else {
                config.fakeLocationEnabled = false;
            }
        } catch (Throwable t) {
            config.fakeLocationEnabled = false;
            Log.w(TAG, "apply fake location failed", t);
        }
    }

    @Override
    protected void onRemoteException(Exception e) {
        resetService();
        ServicesMain.getInstance().invalidate(ServicesNames.LOCATION_MANAGER);
    }
}
