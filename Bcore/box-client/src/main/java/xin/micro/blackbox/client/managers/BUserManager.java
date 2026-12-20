package xin.micro.blackbox.client.managers;

import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.server.user.BUserInfo;
import xin.micro.blackbox.server.user.IBUserManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BUserManager extends BlackManager<IBUserManagerService> {
    private static final BUserManager userManager = new BUserManager();

    public static BUserManager get() {
        return userManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.USER_MANAGER;
    }

    public BUserInfo createUser(int userId) {
        return call(s -> s.createUser(userId), null);
    }

    public void deleteUser(int userId) {
        run(s -> s.deleteUser(userId));
    }

    public List<BUserInfo> getUsers() {
        return call(s -> s.getUsers(), Collections.<BUserInfo>emptyList());
    }
}
