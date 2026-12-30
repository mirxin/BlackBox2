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

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.server.link.ILinkManager;
import xin.micro.blackbox.share.ServicesNames;

/** Client facade for the native link registry in the {@code :black} process. */
public class BLinkManager extends BlackManager<ILinkManager> {

    // Row field indexes, in sync with BLinkManagerService and native link_service.cpp.
    public static final int FIELD_PID = 0;
    public static final int FIELD_VPID = 1;
    public static final int FIELD_PARENT_VPID = 2;
    public static final int FIELD_VUID = 3;
    public static final int FIELD_USER_ID = 4;
    public static final int FIELD_PACKAGE_NAME = 5;
    public static final int FIELD_PROCESS_NAME = 6;
    public static final int FIELD_COUNT = 7;

    private static final BLinkManager instance = new BLinkManager();

    private BLinkManager() {
    }

    public static BLinkManager get() {
        return instance;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.LINK_MANAGER;
    }

    public boolean isReady() {
        return getService() != null;
    }

    @NonNull
    public String[] getClients() {
        String[] rows = call(s -> s.getClients(), null);
        return rows != null ? rows : new String[0];
    }

    public int getClientCount() {
        return call(s -> s.getClientCount(), 0);
    }

    @NonNull
    public List<Client> getClientList() {
        String[] rows = getClients();
        if (rows.length == 0) {
            return Collections.emptyList();
        }
        List<Client> result = new ArrayList<>(rows.length);
        for (String row : rows) {
            Client client = Client.parse(row);
            if (client != null) {
                result.add(client);
            }
        }
        return result;
    }

    public int quit(int pid) {
        if (pid <= 0) {
            return 0;
        }
        return call(s -> s.quit(pid), 0);
    }

    public int quitAll() {
        return call(s -> s.quitAll(), 0);
    }

    public int setHiddenLibraries(@Nullable String... libraries) {
        if (libraries == null) {
            return 0;
        }
        List<String> list = new ArrayList<>(libraries.length);
        Collections.addAll(list, libraries);
        return setHiddenLibraries(list);
    }

    public int setHiddenLibraries(@Nullable List<String> libraries) {
        if (libraries == null) {
            return 0;
        }
        String[] rows = libraries.toArray(new String[0]);
        return call(s -> s.setHiddenLibraries(rows), 0);
    }

    @Nullable
    public byte[] invokeClient(int pid, int functionId, @Nullable byte[] payload) {
        if (pid <= 0) {
            return null;
        }
        return call(s -> s.invokeClient(pid, functionId, payload), null);
    }

    public void invalidate() {
        resetService();
        ServicesMain.getInstance().invalidate(ServicesNames.LINK_MANAGER);
    }

    @Override
    protected void onRemoteException(Exception e) {
        invalidate();
    }

    public static final class Client {

        public final int pid;
        public final int vpid;
        /** -1 marks the main process of a virtual app. */
        public final int parentVpid;
        public final int vuid;
        public final int userId;
        /** May be empty: exec'd native children know only their ancestry. */
        @NonNull
        public final String packageName;
        @NonNull
        public final String processName;

        private Client(int pid, int vpid, int parentVpid, int vuid, int userId,
                       @NonNull String packageName, @NonNull String processName) {
            this.pid = pid;
            this.vpid = vpid;
            this.parentVpid = parentVpid;
            this.vuid = vuid;
            this.userId = userId;
            this.packageName = packageName;
            this.processName = processName;
        }

        @Nullable
        public static Client parse(@Nullable String row) {
            if (row == null) {
                return null;
            }
            // Package/process names never contain commas; processName may be empty.
            String[] parts = row.split(",", FIELD_COUNT);
            if (parts.length < FIELD_COUNT) {
                return null;
            }
            int pid;
            int vpid;
            int parentVpid;
            int vuid;
            int userId;
            try {
                pid = Integer.parseInt(parts[FIELD_PID].trim());
                vpid = Integer.parseInt(parts[FIELD_VPID].trim());
                parentVpid = Integer.parseInt(parts[FIELD_PARENT_VPID].trim());
                vuid = Integer.parseInt(parts[FIELD_VUID].trim());
                userId = Integer.parseInt(parts[FIELD_USER_ID].trim());
            } catch (NumberFormatException e) {
                return null;
            }
            if (pid <= 0) {
                return null;
            }
            return new Client(pid, vpid, parentVpid, vuid, userId,
                    parts[FIELD_PACKAGE_NAME], parts[FIELD_PROCESS_NAME]);
        }

        private static void append(StringBuilder builder, String key, int value) {
            if (value <= 0) {
                return;
            }
            if (builder.length() > 0) {
                builder.append("  ");
            }
            builder.append(key).append('=').append(value);
        }

        @NonNull
        public String displayName() {
            if (!processName.isEmpty()) {
                return processName;
            }
            if (!packageName.isEmpty()) {
                return packageName;
            }
            return "pid " + pid;
        }

        @NonNull
        public String detail() {
            StringBuilder builder = new StringBuilder();
            if (!packageName.isEmpty()) {
                builder.append(packageName);
            }
            append(builder, "pid", pid);
            append(builder, "vpid", vpid);
            if (parentVpid >= 0) {
                append(builder, "parent", parentVpid);
            }
            append(builder, "vuid", vuid);
            append(builder, "user", userId);
            return builder.toString();
        }

        @NonNull
        @Override
        public String toString() {
            return displayName() + " (" + detail() + ")";
        }
    }
}
