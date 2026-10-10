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
