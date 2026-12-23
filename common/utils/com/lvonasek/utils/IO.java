package com.lvonasek.utils;

import android.util.Log;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

public class IO {

    private static final int BUFFER_SIZE = 65536;
    private static final String TAG = "arcore_app";

    public static void copy(File src, File dst) {
        if (!copyFile(src, dst))
            Log.e(TAG, "Copying " + src + " to " + dst + " failed");
    }

    /** Tests only (null in the app): runs before every change to a file, to fail it or to kill the app there. */
    public static volatile Runnable onStep = null;

    public static void step() {
        Runnable r = onStep;
        if (r != null)
            r.run();
    }

    /** Waits until a file is really on the storage (not in tests: they kill the app, not the phone). */
    public static void sync(FileDescriptor file) throws IOException {
        if (onStep == null)
            file.sync();
    }

    /** Copies one file; returns false (and removes a partial copy) on any error. */
    public static boolean copyFile(File src, File dst) {
        boolean ok = false;
        try (FileInputStream in = new FileInputStream(src);
             FileOutputStream out = new FileOutputStream(dst)) {
            byte[] buf = new byte[BUFFER_SIZE];
            int len;
            while ((len = in.read(buf)) > 0) {
                step();
                out.write(buf, 0, len);
            }
            sync(out.getFD());
            ok = dst.length() == src.length();
        } catch (Exception e) {
            e.printStackTrace();
        }
        if (!ok && dst.exists() && !dst.delete())
            Log.e(TAG, "Unable to remove the partial copy " + dst);
        return ok;
    }

    /** Renames a file or folder within one storage in one step, replacing a file of that name. */
    public static boolean rename(File src, File dst) {
        try {
            step();
            Files.move(src.toPath(), dst.toPath(), StandardCopyOption.ATOMIC_MOVE);
            return true;
        } catch (Exception e) {
            Log.w(TAG, src + " not renamed to " + dst + ": " + e);
            return false;
        }
    }

    /** Moves a file, also to another storage. */
    public static boolean move(File src, File dst) {
        step();
        return src.renameTo(dst) || (copyFile(src, dst) && src.delete());
    }

    public static void deleteRecursive(File fileOrDirectory) {
        try {
            if (fileOrDirectory.isDirectory())
                for (File child : fileOrDirectory.listFiles())
                    deleteRecursive(child);

            step();
            if (fileOrDirectory.delete())
                Log.d(TAG, fileOrDirectory + " deleted");
        } catch (Exception e) {
            e.printStackTrace();
        }
    }

    public static boolean unzip(String path, InputStream is) {
        try {
            String filename;
            ZipInputStream zis = new ZipInputStream(new BufferedInputStream(is));
            ZipEntry ze;
            byte[] buffer = new byte[BUFFER_SIZE];
            int count;

            while ((ze = zis.getNextEntry()) != null) {
                filename = ze.getName();

                //https://support.google.com/faqs/answer/9294009
                File file = new File(path, filename);
                String canonicalPath = file.getCanonicalPath();
                if (!canonicalPath.startsWith(path)) {
                    String canonical = canonicalPath.replace("/data/data/", "/data/user/0/");
                    if (!canonical.startsWith(path)) {
                        throw new SecurityException();
                    }
                }

                // Need to create directories if not exists, or
                // it will generate an Exception...
                if (ze.isDirectory()) {
                    if (file.mkdirs()) {
                        Log.d(TAG, "Directory" + file.getAbsolutePath() + " created");
                    }
                    continue;
                }

                if (!file.getParentFile().exists()) {
                    if (file.getParentFile().mkdirs()) {
                        Log.d(TAG, "Directory" + file.getAbsolutePath() + " created");
                    }
                }

                FileOutputStream fout = new FileOutputStream(file.getAbsolutePath());
                while ((count = zis.read(buffer)) != -1) {
                    fout.write(buffer, 0, count);
                }

                fout.close();
                zis.closeEntry();
            }
            zis.close();
        }
        catch(Exception e)
        {
            e.printStackTrace();
            return false;
        }
        return true;
    }

    public static void zip(List<String> files, String zip) throws Exception {
        try (ZipOutputStream out = new ZipOutputStream(new BufferedOutputStream(new FileOutputStream(zip))))
        {
            out.setMethod(ZipOutputStream.DEFLATED);
            out.setLevel(9);
            byte data[] = new byte[BUFFER_SIZE];
            for (String file : files)
            {
                FileInputStream fi = new FileInputStream(file);
                try (BufferedInputStream origin = new BufferedInputStream(fi, BUFFER_SIZE))
                {
                    ZipEntry entry = new ZipEntry(file.substring(file.lastIndexOf("/") + 1));
                    out.putNextEntry(entry);
                    int count;
                    while ((count = origin.read(data, 0, BUFFER_SIZE)) != -1)
                    {
                        out.write(data, 0, count);
                    }
                }
            }
        }
    }
}
