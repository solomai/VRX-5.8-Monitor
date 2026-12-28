// SPDX-License-Identifier: GPL-2.0-only
// Files on the phone: the gallery shows recordings, the log is handed to another program
package org.vrx.app;

import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.util.Log;

import androidx.core.content.FileProvider;

import java.io.File;
import java.util.ArrayList;
import java.util.HashSet;

public final class Files {
    private static final HashSet<String> added = new HashSet<>();

    private Files() {}

    private static void start(Context context, Intent intent) {
        try {
            context.startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (ActivityNotFoundException e) {
            Log.w("vrx", "nothing to open the file with");
        }
    }

    private static void view(Context context, Uri file) {
        start(context, new Intent(Intent.ACTION_VIEW, file).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
    }

    public static void show(Context context, String path) {
        if (path.startsWith("content:")) {                  // in a folder the user picked: Folders
            view(context, Uri.parse(path));
            return;
        }
        MediaScannerConnection.scanFile(context, new String[] {path}, null, (same, uri) -> {
            if (uri != null) view(context, uri);
        });
    }

    // The gallery does not notice a file written by its path. Along with this one go the others it may not know of: every
    // part of a split recording except the last, and what a crash left
    public static void add(Context context, String path) {
        if (path.startsWith("content:")) return;            // that folder tells the gallery itself
        final String kind = path.substring(path.lastIndexOf('.'));
        final ArrayList<String> fresh = new ArrayList<>();
        fresh.add(path);
        added.add(path);
        final File[] all = new File(path).getParentFile().listFiles((folder, name) -> name.startsWith("VRX_") && name.endsWith(kind));
        if (all != null)
            for (File one : all)
                if (added.add(one.getPath())) fresh.add(one.getPath());
        MediaScannerConnection.scanFile(context, fresh.toArray(new String[0]), null, null);
    }

    // The file must be in the app's own folder
    public static void share(Context context, String path) {
        final Uri uri = FileProvider.getUriForFile(context, context.getPackageName() + ".qtprovider", new File(path));
        final Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_STREAM, uri)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        send.setClipData(ClipData.newRawUri("", uri));
        start(context, Intent.createChooser(send, null));
    }
}
