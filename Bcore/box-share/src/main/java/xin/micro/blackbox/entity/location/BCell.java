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

package xin.micro.blackbox.entity.location;

import android.os.Parcel;
import android.os.Parcelable;

/**
 * Ported from the upstream snapshot's {@code entity/location/BCell} (missing from that snapshot).
 *
 * <p>Parcelable description of a fake cell tower. It carries the common GSM/CDMA identity tuple so
 * a telephony hook can build a framework {@code CellInfo} from it. Storage and transport are wired
 * through {@link xin.micro.blackbox.server.location.IBLocationManagerService}; the telephony-side
 * consumer is not ported yet (the upstream consumer returned {@code BCell} where the framework
 * expects {@code CellInfo}, so it was broken).</p>
 */
public class BCell implements Parcelable {

    /** Network type, e.g. {@code TelephonyManager.NETWORK_TYPE_GSM} / {@code _CDMA}. */
    public int type;
    public int mcc;
    public int mnc;
    public int lac;
    public int cid;
    public int psc;
    public int arfcn;

    public BCell() {
    }

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(Parcel dest, int flags) {
        dest.writeInt(this.type);
        dest.writeInt(this.mcc);
        dest.writeInt(this.mnc);
        dest.writeInt(this.lac);
        dest.writeInt(this.cid);
        dest.writeInt(this.psc);
        dest.writeInt(this.arfcn);
    }

    protected BCell(Parcel in) {
        this.type = in.readInt();
        this.mcc = in.readInt();
        this.mnc = in.readInt();
        this.lac = in.readInt();
        this.cid = in.readInt();
        this.psc = in.readInt();
        this.arfcn = in.readInt();
    }

    public static final Creator<BCell> CREATOR = new Creator<BCell>() {
        @Override
        public BCell createFromParcel(Parcel source) {
            return new BCell(source);
        }

        @Override
        public BCell[] newArray(int size) {
            return new BCell[size];
        }
    };
}
