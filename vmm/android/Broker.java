// SPDX-License-Identifier: GPL-2.0-only
package org.hosted.linux;

import android.app.BroadcastOptions;
import android.content.Context;
import android.content.Intent;
import android.hardware.display.DisplayManager;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Binder;
import android.os.Bundle;
import android.os.Looper;
import android.os.Parcel;
import android.view.Display;
import android.view.SurfaceControl;
import java.io.IOException;

/** Android app_process owned by the VMM. A window is an optional observer. */
public final class Broker extends Binder {
    private static native int stream(int fd, int refreshHz);
    private static native void window(SurfaceControl parent, int width, int height, int viewerFd);
    private static int viewerFd = -1;
    private static native void input(int type, int a, int b);
    private final int uid;
    private boolean visible;
    private boolean active = true;

    private Broker(int uid) { this.uid = uid; }

    @Override protected synchronized boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
        if (!active || Binder.getCallingUid() != uid) return false;
        if (code == FIRST_CALL_TRANSACTION + 1) {
            int type = data.readInt(), a = data.readInt(), b = data.readInt();
            data.enforceNoDataAvail();
            if (!visible || type < 1 || type > 6) return false;
            input(type, a, b);
            return true;
        }
        if (code != FIRST_CALL_TRANSACTION) return false;
        SurfaceControl parent = data.readTypedObject(SurfaceControl.CREATOR);
        try {
            int width = data.readInt(), height = data.readInt();
            data.enforceNoDataAvail();
            if (parent != null && (!parent.isValid() || width < 1 || height < 1 ||
                                   width > 16384 || height > 16384))
                return false;
            visible = parent != null;
            if (!visible) input(7, 0, 0);
            window(parent, width, height, viewerFd);
            return true;
        } finally {
            if (parent != null) parent.release();
        }
    }

    private synchronized void disconnect() {
        active = false;
        input(7, 0, 0);
        window(null, 0, 0, viewerFd);
    }

    private static void observe(Context context, int uid) {
        LocalSocketAddress address = new LocalSocketAddress("hosted.vdrm.window");
        while (true) {
            try (LocalSocket peer = new LocalSocket()) {
                peer.connect(address);
                peer.setSoTimeout(1500);
                if (peer.getPeerCredentials().getUid() == uid && peer.getInputStream().read() == 1) {
                    peer.setSoTimeout(0);
                    Broker channel = new Broker(uid);
                    try {
                        Intent request = new Intent("org.hosted.linux.VIEW")
                            .setPackage("com.vdrm.consumer").setFlags(Intent.FLAG_RECEIVER_REGISTERED_ONLY);
                        Bundle extra = new Bundle();
                        extra.putBinder("stream", channel);
                        request.putExtras(extra);
                        BroadcastOptions op = BroadcastOptions.makeBasic().setShareIdentityEnabled(true);
                        context.sendBroadcast(request, null, op.toBundle());
                        System.err.println("viewer: connected uid=" + uid);
                        peer.getInputStream().read();
                    } finally {
                        channel.disconnect();
                        System.err.println("viewer: disconnected");
                    }
                }
            } catch (IOException absent) {
                // No observer yet. The native loop still advances scanout.
            }
            android.os.SystemClock.sleep(500);
        }
    }

    public static void main(String[] args) throws Exception {
        int uid = Integer.parseInt(args[0]);
        viewerFd = Integer.parseInt(args[2]);
        System.load(args[1]);
        // app_process has no Application. Only this framework-side bootstrap
        // needs ActivityThread. The APK uses public Android APIs.
        Looper.prepareMainLooper();
        Class<?> thread = Class.forName("android.app.ActivityThread");
        Object app = thread.getMethod("systemMain").invoke(null);
        Context context = (Context)thread.getMethod("getSystemContext").invoke(app);
        Thread observer = new Thread(() -> observe(context, uid), "HostedObserver");
        observer.setDaemon(true);
        observer.start();
        DisplayManager manager = context.getSystemService(DisplayManager.class);
        Display display = manager == null ? null : manager.getDisplay(Display.DEFAULT_DISPLAY);
        int refreshHz = display == null ? 0 : Math.round(display.getMode().getRefreshRate());
        System.exit(stream(3, refreshHz));
    }
}
