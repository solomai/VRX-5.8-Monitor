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

public final class Files {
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

    // The file must be in the app's own folder
    public static void share(Context context, String path) {
        final Uri uri = FileProvider.getUriForFile(context, context.getPackageName() + ".qtprovider", new File(path));
        final Intent send = new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_STREAM, uri)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        send.setClipData(ClipData.newRawUri("", uri));
        start(context, Intent.createChooser(send, null));
    }
}
