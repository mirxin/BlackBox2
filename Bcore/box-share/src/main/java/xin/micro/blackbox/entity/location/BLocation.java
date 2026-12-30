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

import android.location.Location;
import android.os.Build;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.SystemClock;

public class BLocation implements Parcelable {

    public double latitude;
    public double longitude;
    public float accuracy = 3f;
    public double altitude;
    public float speed;
    public float bearing;
    public String provider = "gps";
    public long time;
    public long elapsedRealtimeNanos;

    public BLocation() {
    }

    public BLocation(double latitude, double longitude) {
        this.latitude = latitude;
        this.longitude = longitude;
    }

    /** Converts to the framework {@link Location} handed to location listeners. */
    public Location convert2SystemLocation() {
        Location location = new Location(provider != null ? provider : "gps");
        location.setLatitude(latitude);
        location.setLongitude(longitude);
        location.setAccuracy(accuracy);
        location.setAltitude(altitude);
        location.setSpeed(speed);
        location.setBearing(bearing);
        location.setTime(time > 0 ? time : System.currentTimeMillis());
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            location.setElapsedRealtimeNanos(elapsedRealtimeNanos > 0
                    ? elapsedRealtimeNanos
                    : SystemClock.elapsedRealtimeNanos());
        }
        return location;
    }

    @Override
    public boolean equals(Object o) {
        if (this == o) {
            return true;
        }
        if (!(o instanceof BLocation)) {
            return false;
        }
        BLocation other = (BLocation) o;
        return Double.compare(other.latitude, latitude) == 0
                && Double.compare(other.longitude, longitude) == 0
                && Double.compare(other.altitude, altitude) == 0
                && Float.compare(other.accuracy, accuracy) == 0
                && Float.compare(other.speed, speed) == 0
                && Float.compare(other.bearing, bearing) == 0;
    }

    @Override
    public int hashCode() {
        int result = 17;
        long latBits = Double.doubleToLongBits(latitude);
        long lonBits = Double.doubleToLongBits(longitude);
        result = 31 * result + (int) (latBits ^ (latBits >>> 32));
        result = 31 * result + (int) (lonBits ^ (lonBits >>> 32));
        result = 31 * result + Float.floatToIntBits(accuracy);
        return result;
    }

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(Parcel dest, int flags) {
        dest.writeDouble(this.latitude);
        dest.writeDouble(this.longitude);
        dest.writeFloat(this.accuracy);
        dest.writeDouble(this.altitude);
        dest.writeFloat(this.speed);
        dest.writeFloat(this.bearing);
        dest.writeString(this.provider);
        dest.writeLong(this.time);
        dest.writeLong(this.elapsedRealtimeNanos);
    }

    protected BLocation(Parcel in) {
        this.latitude = in.readDouble();
        this.longitude = in.readDouble();
        this.accuracy = in.readFloat();
        this.altitude = in.readDouble();
        this.speed = in.readFloat();
        this.bearing = in.readFloat();
        this.provider = in.readString();
        this.time = in.readLong();
        this.elapsedRealtimeNanos = in.readLong();
    }

    public static final Creator<BLocation> CREATOR = new Creator<BLocation>() {
        @Override
        public BLocation createFromParcel(Parcel source) {
            return new BLocation(source);
        }

        @Override
        public BLocation[] newArray(int size) {
            return new BLocation[size];
        }
    };
}
