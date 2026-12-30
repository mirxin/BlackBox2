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
package xin.micro.blackbox.client.hook.proxies.location;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

import xin.micro.blackbox.utils.compat.BuildCompat;

// Fixed 4-satellite GNSS payload for fake-location callbacks.
final class FakeGpsStatus {

    private static final int SV_COUNT = 4;
    private static final int[] PRNS = {12, 15, 19, 31};
    private static final float[] SNRS = {36f, 15f, 30f, 19f};
    private static final float[] ELEVATIONS = {5f, 41f, 38f, 56f};
    private static final float[] AZIMUTHS = {159f, 87f, 262f, 146f};
    private static final int EPHEMERIS_MASK = 0x0F;
    private static final int ALMANAC_MASK = 0x0F;
    private static final int USED_IN_FIX_MASK = 0x0F;
    private static final float[] CARRIER_FREQS =
            {1575420000f, 1575420000f, 1575420000f, 1575420000f};

    private FakeGpsStatus() {
    }

    static void invokeSvStatusChanged(Object transport) {
        if (transport == null) {
            return;
        }
        try {
            Class<?> type = transport.getClass();
            if (mirror.android.location.LocationManager.GnssStatusListenerTransport.TYPE != null
                    && type == mirror.android.location.LocationManager.GnssStatusListenerTransport.TYPE) {
                if (BuildCompat.isOreo()
                        && mirror.android.location.LocationManager.GnssStatusListenerTransportO.onSvStatusChanged != null) {
                    mirror.android.location.LocationManager.GnssStatusListenerTransportO.onSvStatusChanged
                            .call(transport, SV_COUNT, PRNS, SNRS, ELEVATIONS, AZIMUTHS, CARRIER_FREQS);
                } else if (mirror.android.location.LocationManager.GnssStatusListenerTransport.onSvStatusChanged != null) {
                    mirror.android.location.LocationManager.GnssStatusListenerTransport.onSvStatusChanged
                            .call(transport, SV_COUNT, PRNS, SNRS, ELEVATIONS, AZIMUTHS);
                }
            } else if (mirror.android.location.LocationManager.GpsStatusListenerTransport.TYPE != null
                    && type == mirror.android.location.LocationManager.GpsStatusListenerTransport.TYPE) {
                if (mirror.android.location.LocationManager.GpsStatusListenerTransport.onSvStatusChanged != null) {
                    mirror.android.location.LocationManager.GpsStatusListenerTransport.onSvStatusChanged
                            .call(transport, SV_COUNT, PRNS, SNRS, ELEVATIONS, AZIMUTHS,
                                    EPHEMERIS_MASK, ALMANAC_MASK, USED_IN_FIX_MASK);
                }
            }
        } catch (Throwable ignored) {
            // ROM-specific signature; skip.
        }
    }

    static void invokeNmeaReceived(Object transport, double latitude, double longitude) {
        if (transport == null) {
            return;
        }
        try {
            String[] sentences = buildNmea(latitude, longitude);
            if (mirror.android.location.LocationManager.GnssStatusListenerTransport.onNmeaReceived != null) {
                for (String sentence : sentences) {
                    mirror.android.location.LocationManager.GnssStatusListenerTransport.onNmeaReceived
                            .call(transport, System.currentTimeMillis(), sentence);
                }
            } else if (mirror.android.location.LocationManager.GpsStatusListenerTransport.onNmeaReceived != null) {
                for (String sentence : sentences) {
                    mirror.android.location.LocationManager.GpsStatusListenerTransport.onNmeaReceived
                            .call(transport, System.currentTimeMillis(), sentence);
                }
            }
        } catch (Throwable ignored) {
            // ROM-specific signature; skip.
        }
    }

    private static String[] buildNmea(double latitude, double longitude) {
        String date = new SimpleDateFormat("HHmmss.SS", Locale.US).format(new Date());
        String lat = gpsLat(latitude);
        String lon = gpsLat(longitude);
        String latNw = latitude >= 0 ? "N" : "S";
        String lonSe = longitude >= 0 ? "E" : "W";
        String gpgga = checksum(String.format(Locale.US, "$GPGGA,%s,%s,%s,%s,%s,1,%02d,692,.00,M,.00,M,,,",
                date, lat, latNw, lon, lonSe, SV_COUNT));
        String gprmc = checksum(String.format(Locale.US, "$GPRMC,%s,A,%s,%s,%s,%s,0,0,260717,,,A,",
                date, lat, latNw, lon, lonSe));
        return new String[]{
                "$GPGSV,1,1,04,12,05,159,36,15,41,087,15,19,38,262,30,31,56,146,19,*73",
                gpgga,
                "$GPVTG,0,T,0,M,0,N,0,K,A,*25",
                gprmc,
                "$GPGSA,A,2,12,15,19,31,,,,,,,,,604,712,986,*27"
        };
    }

    private static String gpsLat(double value) {
        double abs = Math.abs(value);
        int degrees = (int) abs;
        double minutes = (abs - degrees) * 60.0d;
        return String.format(Locale.US, "%02d%06.3f", degrees, minutes);
    }

    private static String checksum(String nmea) {
        int checksum = 0;
        for (int i = 1; i < nmea.length(); i++) {
            char c = nmea.charAt(i);
            if (c == '*') {
                break;
            }
            checksum ^= c;
        }
        return nmea + "*" + String.format(Locale.US, "%02X", checksum);
    }
}
