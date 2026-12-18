package xin.micro.blackbox.client.managers;

import android.os.RemoteException;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.entity.location.BCell;
import xin.micro.blackbox.entity.location.BLocation;
import xin.micro.blackbox.entity.location.BLocationConfig;
import xin.micro.blackbox.server.location.IBLocationManagerService;
import xin.micro.blackbox.share.ServicesNames;

/**
 * Ported from the upstream snapshot's {@code fake/frameworks/BLocationManager} and localised to
 * BlackBox-Main.
 *
 * <p>Client handle for the fake-location store. BlackBox-Main previously exposed no API at all: the
 * client-side fake-location support ({@code LocationManagerStub} + {@code FakeLocationDispatcher})
 * reads {@code DeviceConfig}, but nothing ever wrote it. With this manager the host can configure a
 * per-app or global fake location at runtime, and {@link #applyToDeviceConfig(String, int)} copies
 * the effective value into the bound guest process.</p>
 */
public class BLocationManager extends BlackManager<IBLocationManagerService> {

    private static final BLocationManager instance = new BLocationManager();

    public static final int CLOSE_MODE = BLocationConfig.CLOSE_MODE;
    public static final int GLOBAL_MODE = BLocationConfig.GLOBAL_MODE;
    public static final int OWN_MODE = BLocationConfig.OWN_MODE;

    public static BLocationManager get() {
        return instance;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.LOCATION_MANAGER;
    }

    /**
     * Whether the current guest app has fake location enabled.
     */
    public static boolean isFakeLocationEnable() {
        return get().getPattern(BClient.getUserId(), BClient.getVPackageName()) != CLOSE_MODE;
    }

    public static void disableFakeLocation(int userId, String pkg) {
        get().setPattern(userId, pkg, CLOSE_MODE);
    }

    public void setPattern(int userId, String pkg, int pattern) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.setPattern(userId, pkg, pattern);
        } catch (RemoteException e) {
            onRemoteException();
        }
    }

    public int getPattern(int userId, String pkg) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return CLOSE_MODE;
        }
        try {
            return service.getPattern(userId, pkg);
        } catch (RemoteException e) {
            onRemoteException();
        }
        return CLOSE_MODE;
    }

    public void setLocation(int userId, String pkg, BLocation location) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.setLocation(userId, pkg, location);
        } catch (RemoteException e) {
            onRemoteException();
        }
    }

    public BLocation getLocation(int userId, String pkg) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.getLocation(userId, pkg);
        } catch (RemoteException e) {
            onRemoteException();
        }
        return null;
    }

    public void setGlobalLocation(BLocation location) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.setGlobalLocation(location);
        } catch (RemoteException e) {
            onRemoteException();
        }
    }

    public BLocation getGlobalLocation() {
        IBLocationManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.getGlobalLocation();
        } catch (RemoteException e) {
            onRemoteException();
        }
        return null;
    }

    public void setCell(int userId, String pkg, BCell cell) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.setCell(userId, pkg, cell);
        } catch (RemoteException e) {
            onRemoteException();
        }
    }

    public BCell getCell(int userId, String pkg) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.getCell(userId, pkg);
        } catch (RemoteException e) {
            onRemoteException();
        }
        return null;
    }

    public void setAllCell(int userId, String pkg, List<BCell> cells) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.setAllCell(userId, pkg, cells);
        } catch (RemoteException e) {
            onRemoteException();
        }
    }

    public List<BCell> getAllCell(int userId, String pkg) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return new ArrayList<>();
        }
        try {
            List<BCell> result = service.getAllCell(userId, pkg);
            return result != null ? result : new ArrayList<BCell>();
        } catch (RemoteException e) {
            onRemoteException();
        }
        return new ArrayList<>();
    }

    public void setNeighboringCell(int userId, String pkg, List<BCell> cells) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return;
        }
        try {
            service.setNeighboringCell(userId, pkg, cells);
        } catch (RemoteException e) {
            onRemoteException();
        }
    }

    public List<BCell> getNeighboringCell(int userId, String pkg) {
        IBLocationManagerService service = getService();
        if (service == null) {
            return new ArrayList<>();
        }
        try {
            List<BCell> result = service.getNeighboringCell(userId, pkg);
            return result != null ? result : new ArrayList<BCell>();
        } catch (RemoteException e) {
            onRemoteException();
        }
        return new ArrayList<>();
    }

    /**
     * Copies the effective server-side configuration into this process's {@link DeviceConfig}, which
     * is what the already-ported {@code LocationManagerStub} / {@code FakeLocationDispatcher} read.
     * Called from {@code BClient} when a guest process is bound.
     */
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
        }
    }

    private void onRemoteException() {
        // The server process may have been restarted; drop the cached binder so the next call
        // re-resolves it through BindProvider.
        ServicesMain.getInstance().invalidate(ServicesNames.LOCATION_MANAGER);
    }
}
