// SPDX-License-Identifier: GPL-2.0-only
package org.hosted.linux;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.inspector.WindowInspector;
import java.io.IOException;

/** In the VDRM process. Only the window's parent leaves the app. */
public final class Viewer extends BroadcastReceiver {
    private static final String TAG = "HostedView";
    private static Viewer receiver;
    private static SurfaceView view;
    private static IBinder host;
    private static long owner;
    private static boolean paused;

    private static SurfaceView find(View v, Surface target) {
        if (v instanceof SurfaceView && ((SurfaceView)v).getHolder().getSurface() == target)
            return (SurfaceView)v;
        if (v instanceof ViewGroup) {
            ViewGroup group = (ViewGroup)v;
            for (int i = 0; i < group.getChildCount(); i++) {
                SurfaceView result = find(group.getChildAt(i), target);
                if (result != null) return result;
            }
        }
        return null;
    }

    // Liveness only. The broker observes EOF on process death, even if
    // Android never reaches onPause or surfaceDestroyed.
    private static void listen() {
        try (LocalServerSocket listener = new LocalServerSocket("hosted.vdrm.window")) {
            for (;;) {
                try (LocalSocket client = listener.accept()) {
                    if (client.getPeerCredentials().getUid() == 0) {
                        client.getOutputStream().write(1);
                        client.getInputStream().read();
                    }
                } catch (IOException disconnected) {
                    // Accept the next VM.
                }
            }
        } catch (IOException e) {
            Log.e(TAG, "Window endpoint unavailable", e);
        }
    }

    // The Activity invokes all of these on the UI thread. Do not borrow a
    // SurfaceControl across callbacks or release one owned by SurfaceView.
    public static void window(long id, Surface target, boolean hidden) {
        if (target == null && owner != id) return;
        view = null;
        owner = 0;
        if (target != null) {
            for (View root : WindowInspector.getGlobalWindowViews()) {
                view = find(root, target);
                if (view != null) break;
            }
            if (view != null) {
                owner = id;
                paused = hidden;
                if (receiver == null) {
                    receiver = new Viewer();
                    view.getContext().getApplicationContext().registerReceiver(receiver,
                        new IntentFilter("org.hosted.linux.VIEW"), "android.permission.DUMP",
                        null, Context.RECEIVER_EXPORTED);
                    new Thread(Viewer::listen, "HostedWindow").start();
                }
            } else {
                Log.w(TAG, "Surface has no matching SurfaceView");
            }
        }
        publish();
    }

    public static void pause(long id, boolean value) {
        if (id == owner && paused != value) {
            paused = value;
            publish();
        }
    }

    @Override public void onReceive(Context c, Intent request) {
        if (getSentFromUid() != 0 || request.getExtras() == null) return;
        host = request.getExtras().getBinder("stream");
        publish();
    }

    private static void publish() {
        if (host == null) return;
        SurfaceControl parent = view == null || paused ? null : view.getSurfaceControl();
        if (parent != null && !parent.isValid()) parent = null;
        Parcel p = Parcel.obtain(host);
        try {
            p.writeTypedObject(parent, 0);
            p.writeInt(parent == null ? 0 : view.getWidth());
            p.writeInt(parent == null ? 0 : view.getHeight());
            host.transact(IBinder.FIRST_CALL_TRANSACTION, p, null, IBinder.FLAG_ONEWAY);
        } catch (RemoteException e) {
            host = null;
        } finally {
            p.recycle();
        }
    }
}
