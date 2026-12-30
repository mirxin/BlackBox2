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
