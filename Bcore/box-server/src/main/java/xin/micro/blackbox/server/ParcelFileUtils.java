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

import android.os.Parcel;
import android.util.AtomicFile;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;

import xin.micro.blackbox.utils.CloseUtils;
import xin.micro.blackbox.utils.FileUtils;

/**
 * 服务端「把一小段状态写成一个 Parcel blob」的公共实现。
 *
 * <p>{@code Settings}（uid 配置）、{@code BUserManagerService}（用户信息）、
 * {@code BAccountManagerService}（账户信息）和 {@code BLocationManagerService}（模拟定位配置）
 * 原先各自手写了一遍 <em>Parcel.obtain → AtomicFile.startWrite → writeParcelToOutput →
 * finishWrite/failWrite → recycle</em> 与反向的 <em>exists → FileInputStream →
 * toByteArray → unmarshall → setDataPosition</em>。四份实现的失败处理略有出入（有的漏掉
 * {@code failWrite}、有的把 {@code IOException} 直接吞掉），这里统一成一种：写失败一律回滚
 * 备份文件并返回 false，读不到/读坏一律返回 {@code null} 由调用方决定是否重置。</p>
 */
public final class ParcelFileUtils {

    private static final String TAG = "ParcelFileUtils";

    private ParcelFileUtils() {
    }

    /**
     * 原子写入，失败时回滚旧文件。
     *
     * @return 是否写入成功
     */
    public static boolean writeAtomically(File file, Writer writer) {
        Parcel parcel = Parcel.obtain();
        AtomicFile atomicFile = new AtomicFile(file);
        FileOutputStream outputStream = null;
        try {
            writer.write(parcel);
            outputStream = atomicFile.startWrite();
            FileUtils.writeParcelToOutput(parcel, outputStream);
            atomicFile.finishWrite(outputStream);
            return true;
        } catch (Exception e) {
            Log.w(TAG, "failed to write " + file, e);
            if (outputStream != null) {
                atomicFile.failWrite(outputStream);
            }
            return false;
        } finally {
            CloseUtils.close(outputStream);
            parcel.recycle();
        }
    }

    /**
     * 读取文件并用 {@code reader} 消费反序列化后的 Parcel。
     *
     * @return 是否读取成功（文件不存在、内容损坏或 reader 抛异常都算失败）
     */
    public static boolean read(File file, Reader reader) {
        if (file == null || !file.exists()) {
            return false;
        }
        Parcel parcel = Parcel.obtain();
        try {
            byte[] bytes = FileUtils.toByteArray(file);
            parcel.unmarshall(bytes, 0, bytes.length);
            parcel.setDataPosition(0);
            reader.read(parcel);
            return true;
        } catch (Exception e) {
            Log.w(TAG, "failed to read " + file, e);
            return false;
        } finally {
            parcel.recycle();
        }
    }

    /**
     * 往 {@code file} 原子地写入一个 Parcel 的回调。
     */
    public interface Writer {
        void write(Parcel parcel);
    }

    /**
     * 往 {@code file} 原子地读取一个 Parcel 的回调。
     */
    public interface Reader {
        void read(Parcel parcel);
    }
}
