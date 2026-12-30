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
package xin.micro.blackbox.server;

import android.content.Context;
import android.content.pm.PackageManager;

public class ServiceCore {

    private static ServiceCore INSTANCE;
    private final Context context;

    private ServiceCore(Context context) {
        this.context = context;
    }

    public static void init(Context context) {
        INSTANCE = new ServiceCore(context);
    }

    public static ServiceCore getInstance() {
        return INSTANCE;
    }

    public static PackageManager getPackageManager() {
        return INSTANCE.context.getPackageManager();
    }

    public String getHostPackageName() {
        return context.getPackageName();//xin.micro.blackbox ?
    }

    public Context getContext() {
        return this.context;
    }
}
