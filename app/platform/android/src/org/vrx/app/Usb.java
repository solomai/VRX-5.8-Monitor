// SPDX-License-Identifier: GPL-2.0-only
// USB devices for the core. The system gives them only through UsbManager and only after the user's consent
package org.vrx.app;

import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.util.SparseArray;

public final class Usb {
    private static final int DENIED = -1, GONE = -2;    // VRX_USB_DENIED, VRX_USB_GONE
    private static final SparseArray<UsbDeviceConnection> opened = new SparseArray<>();
    private static final String ANSWER = "org.vrx.app.USB_ANSWER";
    private static String wanted = "";                  // the core wanted to open it, and there is no permission yet
    private static boolean listening = false;

    private Usb() {}

    private static native void said(String text);       // a line to the log: app/platform/usb.cpp

    private static void log(String text) {
        try {
            said(text);
        } catch (UnsatisfiedLinkError e) {              // without the log line the app keeps working
        }
    }

    private static UsbManager manager(Context context) {
        return (UsbManager) context.getSystemService(Context.USB_SERVICE);
    }

    // Android does not tell the speed, but bulk packets are 1024 bytes only on USB 3
    private static boolean usb3(UsbDevice device) {
        for (int i = 0; i < device.getInterfaceCount(); i++) {
            final UsbInterface one = device.getInterface(i);
            for (int e = 0; e < one.getEndpointCount(); e++)
                if (one.getEndpoint(e).getType() == UsbConstants.USB_ENDPOINT_XFER_BULK)
                    return one.getEndpoint(e).getMaxPacketSize() >= 1024;
        }
        return device.getVersion().startsWith("3");
    }

    // A line per device: name, manufacturer, model, 1 for USB 3
    public static String list(Context context) {
        final StringBuilder all = new StringBuilder();
        final UsbManager usb = manager(context);
        if (usb == null) return "";                     // the phone cannot be a host
        for (UsbDevice d : usb.getDeviceList().values())
            all.append(d.getDeviceName()).append(' ').append(d.getVendorId()).append(' ').append(d.getProductId())
                .append(usb3(d) ? " 1\n" : " 0\n");
        return all.toString();
    }

    public static synchronized int open(Context context, String name) {
        final UsbManager usb = manager(context);
        final UsbDevice device = usb == null ? null : usb.getDeviceList().get(name);
        if (device == null) return GONE;
        if (!usb.hasPermission(device)) {
            wanted = name;
            return DENIED;
        }
        try {
            final UsbDeviceConnection connection = usb.openDevice(device);
            if (connection == null) {
                log("the system does not open " + name);
                return GONE;
            }
            opened.put(connection.getFileDescriptor(), connection);
            return connection.getFileDescriptor();
        } catch (SecurityException e) {                 // the permission has just disappeared together with the device
            return DENIED;
        }
    }

    public static synchronized void close(int descriptor) {
        final UsbDeviceConnection connection = opened.get(descriptor);
        opened.remove(descriptor);
        if (connection != null) connection.close();
    }

    // Only the log needs the answer
    private static void listen(Context context) {
        if (listening) return;
        listening = true;
        final BroadcastReceiver receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context from, Intent intent) {
                final UsbManager usb = manager(from);
                final UsbDevice device = usb == null ? null : usb.getDeviceList().get(intent.getStringExtra("name"));
                log("access " + (device == null ? "asked, but the device is gone" : usb.hasPermission(device) ? "allowed" : "refused"));
            }
        };
        final IntentFilter filter = new IntentFilter(ANSWER);
        if (Build.VERSION.SDK_INT >= 33) context.getApplicationContext().registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        else context.getApplicationContext().registerReceiver(receiver, filter);
    }

    // Shows the system request. Does not wait for the answer: the core will see by itself that the device can be opened
    public static synchronized boolean ask(Context context) {
        final UsbManager usb = manager(context);
        final UsbDevice device = usb == null ? null : usb.getDeviceList().get(wanted);
        if (device == null) return false;
        listen(context);
        log("asking for access to " + wanted);
        final Intent answer = new Intent(ANSWER).setPackage(context.getPackageName()).putExtra("name", wanted);
        usb.requestPermission(device, PendingIntent.getBroadcast(context, 0, answer, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
        return true;
    }
}
