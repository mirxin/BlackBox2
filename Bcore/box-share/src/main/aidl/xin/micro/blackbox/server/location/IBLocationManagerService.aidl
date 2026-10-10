// IBLocationManagerService.aidl
package xin.micro.blackbox.server.location;

import xin.micro.blackbox.entity.location.BCell;
import xin.micro.blackbox.entity.location.BLocation;

/**
 * Server-side fake-location store, ported from the upstream snapshot's
 * {@code core/system/location/IBLocationManagerService}.
 *
 * <p>The location listener streaming that upstream implemented server-side is intentionally not
 * part of this interface: BlackBox already delivers fake updates client-side through
 * {@code FakeLocationDispatcher}, and the server config is bridged into {@code DeviceConfig} when a
 * guest process is bound.</p>
 */
interface IBLocationManagerService {

    int getPattern(int userId, String pkg);

    void setPattern(int userId, String pkg, int pattern);

    void setLocation(int userId, String pkg, in BLocation location);

    BLocation getLocation(int userId, String pkg);

    void setGlobalLocation(in BLocation location);

    BLocation getGlobalLocation();

    void setCell(int userId, String pkg, in BCell cell);

    BCell getCell(int userId, String pkg);

    void setAllCell(int userId, String pkg, in List<BCell> cells);

    List<BCell> getAllCell(int userId, String pkg);

    void setNeighboringCell(int userId, String pkg, in List<BCell> cells);

    List<BCell> getNeighboringCell(int userId, String pkg);

    void setGlobalCell(in BCell cell);

    void setGlobalAllCell(in List<BCell> cells);

    void setGlobalNeighboringCell(in List<BCell> cells);

    List<BCell> getGlobalNeighboringCell();
}
