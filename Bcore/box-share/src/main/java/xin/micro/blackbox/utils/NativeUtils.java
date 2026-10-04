package xin.micro.blackbox.utils;

import android.os.Build;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;


/**
 * Created by Milk on 2/24/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class NativeUtils {
    public static final String TAG = "VirtualM";
    private static final String[] FALLBACK_ABIS = {"armeabi", "armeabi-v7a", "arm64-v8a", "x86", "x86_64"};

    public static void copyNativeLib(File apk, File nativeLibDir) throws Exception {
        long startTime = System.currentTimeMillis();
        if (!nativeLibDir.exists()) {
            nativeLibDir.mkdirs();
        }
        try (ZipFile zipfile = new ZipFile(apk.getAbsolutePath())) {
            String[] abiCandidates = getAbiCandidates(Build.SUPPORTED_ABIS, Build.CPU_ABI, Build.CPU_ABI2);
            boolean copied = false;
            for (String abi : abiCandidates) {
                if (findAndCopyNativeLib(zipfile, abi, nativeLibDir)) {
                    copied = true;
                    break;
                }
            }
            if (!copied) {
                Log.w(TAG, "No matching native libraries found for ABI candidates: " + String.join(",", abiCandidates));
            }
        } finally {
            Log.d(TAG, "Done! +" + (System.currentTimeMillis() - startTime) + "ms");
        }
    }

    static String[] getAbiCandidates(String[] supportedAbis, String... preferredAbis) {
        java.util.LinkedHashSet<String> abis = new java.util.LinkedHashSet<>();
        for (String abi : preferredAbis) {
            if (abi != null && !abi.trim().isEmpty()) {
                abis.add(abi);
            }
        }
        if (supportedAbis != null) {
            for (String abi : supportedAbis) {
                if (abi != null && !abi.trim().isEmpty()) {
                    abis.add(abi);
                }
            }
        }
        for (String abi : FALLBACK_ABIS) {
            abis.add(abi);
        }
        return abis.toArray(new String[0]);
    }

    private static boolean findAndCopyNativeLib(ZipFile zipfile, String cpuArch, File nativeLibDir) throws Exception {
        Log.d(TAG, "Try to copy plugin's cup arch: " + cpuArch);
        boolean findLib = false;
        boolean findSo = false;
        byte buffer[] = null;
        String libPrefix = "lib/" + cpuArch + "/";
        ZipEntry entry;
        Enumeration e = zipfile.entries();

        while (e.hasMoreElements()) {
            entry = (ZipEntry) e.nextElement();
            String entryName = entry.getName();
            if (!findLib && !entryName.startsWith("lib/")) {
                continue;
            }
            findLib = true;
            if (!entryName.endsWith(".so") || !entryName.startsWith(libPrefix)) {
                continue;
            }

            if (buffer == null) {
                findSo = true;
                Log.d(TAG, "Found plugin's cup arch dir: " + cpuArch);
                buffer = new byte[8192];
            }

            String libName = entryName.substring(entryName.lastIndexOf('/') + 1);
            Log.d(TAG, "verify so " + libName);
//            File abiDir = new File(nativeLibDir, cpuArch);
//            if (!abiDir.exists()) {
//                abiDir.mkdirs();
//            }

            File libFile = new File(nativeLibDir, libName);
            if (libFile.exists() && libFile.length() == entry.getSize()) {
                makeNativeLibraryReadOnly(libFile);
                Log.d(TAG, libName + " skip copy");
                continue;
            }
            FileOutputStream fos = new FileOutputStream(libFile);
            Log.d(TAG, "copy so " + entry.getName() + " of " + cpuArch);
            copySo(buffer, zipfile.getInputStream(entry), fos);
            makeNativeLibraryReadOnly(libFile);
        }

        if (!findLib) {
            Log.d(TAG, "Fast skip all!");
            return true;
        }

        return findSo;
    }

    private static void makeNativeLibraryReadOnly(File libFile) {
        try {
            FileUtils.chmod(libFile.getAbsolutePath(),
                    FileUtils.FileMode.MODE_IRUSR
                            | FileUtils.FileMode.MODE_IXUSR
                            | FileUtils.FileMode.MODE_IRGRP
                            | FileUtils.FileMode.MODE_IXGRP
                            | FileUtils.FileMode.MODE_IROTH
                            | FileUtils.FileMode.MODE_IXOTH);
        } catch (Exception e) {
            Log.w(TAG, "Unable to make native library read-only: " + libFile, e);
        }
    }

    private static void copySo(byte[] buffer, InputStream input, OutputStream output) throws IOException {
        BufferedInputStream bufferedInput = new BufferedInputStream(input);
        BufferedOutputStream bufferedOutput = new BufferedOutputStream(output);
        int count;

        while ((count = bufferedInput.read(buffer)) > 0) {
            bufferedOutput.write(buffer, 0, count);
        }
        bufferedOutput.flush();
        bufferedOutput.close();
        output.close();
        bufferedInput.close();
        input.close();
    }
}
