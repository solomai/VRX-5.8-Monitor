// SPDX-License-Identifier: GPL-2.0-only
// Folders for videos and screenshots that the user picked. The system gives no path to them, only a content://
// address, so its window picks the folder and DocumentsContract creates the files
package org.vrx.app;

import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.os.StatFs;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.provider.DocumentsContract;
import android.util.SparseArray;

import java.io.File;
import java.io.FileNotFoundException;

public final class Folders {
    private static final String STORAGE = "com.android.externalstorage.documents", PRIMARY = "primary";
    private static final int GONE = -2, FAILED = -5, DENIED = -13;    // ENOENT, EIO, EACCES
    private static final int ACCESS = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
    private static final SparseArray<ParcelFileDescriptor> opened = new SparseArray<>();

    private Folders() {}

    // Some devices have no picker
    public static boolean available(Context context) {
        return new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).resolveActivity(context.getPackageManager()) != null;
    }

    private static Uri document(String folder) {
        final Uri tree = Uri.parse(folder);
        return DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree));
    }

    // A picker opened where files are saved now
    public static Intent picker(String now) {
        final Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        final String shared = Environment.getExternalStorageDirectory().getPath() + "/";
        try {
            if (now.startsWith("content:")) pick.putExtra(DocumentsContract.EXTRA_INITIAL_URI, document(now));
            else if (now.startsWith(shared))
                pick.putExtra(DocumentsContract.EXTRA_INITIAL_URI, DocumentsContract.buildDocumentUri(STORAGE, PRIMARY + ":" + now.substring(shared.length())));
        } catch (IllegalArgumentException e) {                      // the settings were edited by hand: the system opens its own place
        }
        return pick;
    }

    // Access must survive a restart. Empty: the system did not grant it
    public static String take(Context context, Intent answer) {
        final Uri tree = answer == null ? null : answer.getData();
        if (tree == null) return "";
        try {
            context.getContentResolver().takePersistableUriPermission(tree, ACCESS);
            return tree.toString();
        } catch (SecurityException e) {
            return "";
        }
    }

    // For display: DCIM/VRX, SD card/VRX
    public static String name(Context context, String folder) {
        try {
            final String id = DocumentsContract.getTreeDocumentId(Uri.parse(folder));
            final int colon = id.indexOf(':');
            if (STORAGE.equals(Uri.parse(folder).getAuthority()) && colon > 0) {
                final String volume = id.substring(0, colon), inside = id.substring(colon + 1);
                if (volume.equals(PRIMARY)) return inside;
                final StorageManager storage = (StorageManager) context.getSystemService(Context.STORAGE_SERVICE);
                for (StorageVolume one : storage.getStorageVolumes())
                    if (volume.equals(one.getUuid())) return one.getDescription(context) + "/" + inside;
                return id.replace(':', '/');                        // the card was removed
            }
            try (Cursor found = context.getContentResolver().query(document(folder), new String[] {DocumentsContract.Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
                if (found != null && found.moveToFirst() && found.getString(0) != null) return found.getString(0);
            }
            return id;
        } catch (RuntimeException e) {                              // access was revoked, or the program that gave the folder was removed
            return Uri.parse(folder).getLastPathSegment();
        }
    }

    // "descriptor address" or just an error
    public static String create(Context context, String folder, String name) {
        final ContentResolver files = context.getContentResolver();
        Uri file = null;
        int why = FAILED;
        try {
            file = DocumentsContract.createDocument(files, document(folder), name.endsWith(".png") ? "image/png" : "video/mp4", name);
            final ParcelFileDescriptor one = file == null ? null : files.openFileDescriptor(file, "rw");
            if (one != null) {
                synchronized (opened) {
                    opened.put(one.getFd(), one);
                }
                return one.getFd() + " " + file;
            }
        } catch (SecurityException e) {
            why = DENIED;
        } catch (FileNotFoundException | IllegalArgumentException e) {
            why = GONE;
        } catch (RuntimeException e) {                              // a third-party program may throw anything
        }
        if (file != null) remove(context, file.toString());
        return String.valueOf(why);
    }

    // Only after this the system sees the finished file and shows it in the gallery
    public static void close(int descriptor) {
        final ParcelFileDescriptor one;
        synchronized (opened) {
            one = opened.get(descriptor);
            opened.remove(descriptor);
        }
        try {
            if (one != null) one.close();
        } catch (java.io.IOException e) {                           // the data is already written and flushed to disk
        }
    }

    public static void remove(Context context, String file) {
        try {
            DocumentsContract.deleteDocument(context.getContentResolver(), Uri.parse(file));
        } catch (FileNotFoundException | RuntimeException e) {      // already gone
        }
    }

    // Bytes, -1: unknown
    public static long free(Context context, String folder) {
        try {
            final Uri tree = Uri.parse(folder);
            if (!STORAGE.equals(tree.getAuthority())) return -1;
            final String volume = DocumentsContract.getTreeDocumentId(tree).split(":")[0];
            final File at = volume.equals(PRIMARY) || volume.equals("home") ? Environment.getExternalStorageDirectory() : new File("/storage", volume);
            return new StatFs(at.getPath()).getAvailableBytes();
        } catch (RuntimeException e) {
            return -1;
        }
    }
}
