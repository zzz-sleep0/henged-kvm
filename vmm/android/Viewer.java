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
import android.view.InputDevice;
import android.view.MotionEvent;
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
                installMouse(view);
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

    private static int buttons;
    private static float lastX, lastY;
    private static boolean positioned;

    // Consumer places its transparent touch view immediately above SurfaceView.
    // Leave finger events to its touch/trackpad mode and keyboard overlay.
    private static void installMouse(SurfaceView surface) {
        if (!(surface.getParent() instanceof ViewGroup)) return;
        ViewGroup group = (ViewGroup)surface.getParent();
        View overlay = group.getChildAt(group.indexOfChild(surface) + 1);
        if (overlay == null) return;
        overlay.setOnGenericMotionListener(Viewer::mouse);
        overlay.setOnTouchListener(Viewer::mouse);
    }

    private static boolean mouse(View target, MotionEvent e) {
        if (!e.isFromSource(InputDevice.SOURCE_MOUSE) || view == null || paused) return false;
        float scale = Math.min(view.getWidth()/1280f, view.getHeight()/720f);
        if (scale <= 0) return false;
        float x = e.getX()/scale, y = e.getY()/scale;
        if (positioned) {
            int dx = Math.round(x-lastX), dy = Math.round(y-lastY);
            if (dx != 0 || dy != 0) send(2, dx, dy, 0);
            lastX += dx;
            lastY += dy;
        } else {
            lastX = x;
            lastY = y;
        }
        positioned = e.getActionMasked() != MotionEvent.ACTION_HOVER_EXIT;
        int state = e.getActionMasked() == MotionEvent.ACTION_CANCEL ? 0 : e.getButtonState();
        for (int i = 0; i < 5; i++) {
            int bit = 1 << i;
            if (((state ^ buttons) & bit) != 0) send(3, 272 + i, state & bit, 0);
        }
        buttons = state;
        if (e.getActionMasked() == MotionEvent.ACTION_SCROLL) {
            send(4, 0, Math.round(e.getAxisValue(MotionEvent.AXIS_VSCROLL)), 0);
            send(4, 1, Math.round(e.getAxisValue(MotionEvent.AXIS_HSCROLL)), 0);
        }
        return true;
    }

    public static int send(int type, int a, int b, int c) {
        if (host == null || view == null || paused) return -19;
        if (type == 5) {
            float scale = Math.min(view.getWidth()/1280f, view.getHeight()/720f);
            if (scale <= 0) return -19;
            float x = (Float.intBitsToFloat(b) - view.getWidth()/2f)/scale + 640;
            float y = (Float.intBitsToFloat(c) - view.getHeight()/2f)/scale + 360;
            if (!(x >= 0 && x < 1280 && y >= 0 && y < 720)) return 0;
            b = ((int)x << 16) | (int)y;
        }
        Parcel p = Parcel.obtain(host);
        try {
            p.writeInt(type);
            p.writeInt(a);
            p.writeInt(b);
            return host.transact(IBinder.FIRST_CALL_TRANSACTION + 1, p, null, IBinder.FLAG_ONEWAY) ? 0 : -5;
        } catch (RemoteException e) {
            host = null;
            return -19;
        } finally {
            p.recycle();
        }
    }

    private static void publish() {
        if (host == null) return;
        SurfaceControl parent = view == null || paused ? null : view.getSurfaceControl();
        if (parent != null && !parent.isValid()) parent = null;
        if (parent == null) {
            buttons = 0;
            positioned = false;
        }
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
