# SPDX-License-Identifier: GPL-2.0-only
# Test-only app_process entry. Use a normal parent from a SurfaceView in an app.
.class public final LHostedSurface;
.super Ljava/lang/Object;

.method private static native consume(Landroid/view/SurfaceControl;I)I
.end method

.method public static main([Ljava/lang/String;)V
    .locals 4
    const/4 v0, 0x0
    aget-object v0, p0, v0
    invoke-static {v0}, Ljava/lang/System;->load(Ljava/lang/String;)V
    const/4 v0, 0x1
    aget-object v0, p0, v0
    invoke-static {v0}, Ljava/lang/Integer;->parseInt(Ljava/lang/String;)I
    move-result v0

    new-instance v1, Landroid/view/SurfaceControl$Builder;
    invoke-direct {v1}, Landroid/view/SurfaceControl$Builder;-><init>()V
    const-string v2, "Hosted scanout test"
    invoke-virtual {v1, v2}, Landroid/view/SurfaceControl$Builder;->setName(Ljava/lang/String;)Landroid/view/SurfaceControl$Builder;
    invoke-virtual {v1}, Landroid/view/SurfaceControl$Builder;->build()Landroid/view/SurfaceControl;
    move-result-object v2
    invoke-static {v2, v0}, LHostedSurface;->consume(Landroid/view/SurfaceControl;I)I
    move-result v3
    invoke-virtual {v2}, Landroid/view/SurfaceControl;->release()V
    invoke-static {v3}, Ljava/lang/System;->exit(I)V
    return-void
.end method
