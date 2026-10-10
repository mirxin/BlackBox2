package xin.micro.blackbox.entity.location;

import android.os.Parcel;
import android.os.Parcelable;

import java.util.ArrayList;
import java.util.List;

/**
 * Ported from the upstream snapshot's {@code entity/location/BLocationConfig} (missing from that
 * snapshot). Server-side per-application fake-location record.
 *
 * <p>The mode constants live here (in {@code box-share}) so both the client manager and the server
 * service can use them without the server depending on {@code box-client}.</p>
 */
public class BLocationConfig implements Parcelable {

    /** Fake location disabled for this package. */
    public static final int CLOSE_MODE = 0;
    /** Use the globally configured fake location. */
    public static final int GLOBAL_MODE = 1;
    /** Use this package's own fake location. */
    public static final int OWN_MODE = 2;

    public int pattern = CLOSE_MODE;
    public BLocation location;
    public BCell cell;
    public List<BCell> allCell;
    public List<BCell> neighboringCellInfo;

    public BLocationConfig() {
    }

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(Parcel dest, int flags) {
        dest.writeInt(this.pattern);
        dest.writeParcelable(this.location, flags);
        dest.writeParcelable(this.cell, flags);
        dest.writeTypedList(this.allCell);
        dest.writeTypedList(this.neighboringCellInfo);
    }

    protected BLocationConfig(Parcel in) {
        this.pattern = in.readInt();
        this.location = in.readParcelable(BLocation.class.getClassLoader());
        this.cell = in.readParcelable(BCell.class.getClassLoader());
        this.allCell = new ArrayList<>();
        in.readTypedList(this.allCell, BCell.CREATOR);
        this.neighboringCellInfo = new ArrayList<>();
        in.readTypedList(this.neighboringCellInfo, BCell.CREATOR);
    }

    public static final Creator<BLocationConfig> CREATOR = new Creator<BLocationConfig>() {
        @Override
        public BLocationConfig createFromParcel(Parcel source) {
            return new BLocationConfig(source);
        }

        @Override
        public BLocationConfig[] newArray(int size) {
            return new BLocationConfig[size];
        }
    };
}
