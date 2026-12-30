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

package xin.micro.blackbox.client;

import android.content.Context;
import android.util.Log;

public final class ClientCore {
    private static final String TAG = "ClientCore";
    private static ClientCore INSTANCE;
    private final Context context;
    private final String hostPackageName;

    private ClientCore(Context context) {
        this.context = context;
        this.hostPackageName = context.getPackageName();
    }

    public static ClientCore getInstance() {
        return INSTANCE;
    }

    public static void init(Context context) {
        Log.i("[CoreApp]", "EVENT: ClientCore");
        INSTANCE = new ClientCore(context);
        VMCore.load();
        VMCore.native_fakeBuild();
        Log.i(TAG, "ClientCore init completed");
    }

    public String getHostPackageName() {
        return hostPackageName;
    }

    public Context getContext() {
        return context;
    }
}
