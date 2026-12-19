# Hosted scanout for GBM

The optional Guest-side backend provides GBM scanout allocations for the
`hosted` DRM device. It uses Mesa's GBM backend ABI v1 and the distribution's
own `dri_gbm.so`. Run it with matching [Guest and VMM components](../../docs/HOSTED-KGSL.md)
and a trusted Android buffer owner. A foreground VMM needs both the owner
socket and the pixel DMA-BUFs at launch.

## Build and select

On an ARM64 glibc Guest with the libdrm and GBM development headers,
including `gbm_backend_abi.h`, run the following from the repository root.

```sh
make -C guest/gbm check
```

Install `hosted_gbm.so` beside the vendor's `dri_gbm.so`, or use a
private directory with both libraries. Keep the originals intact. These
settings select the tested KGSL rendering path for that process.

```sh
export GBM_BACKENDS_PATH=/path/to/private/gbm
unset GBM_BACKEND
export MESA_LOADER_DRIVER_OVERRIDE=kgsl
export FD_KGSL_ENABLE_DMABUF=1
```

libgbm discovers `hosted_gbm.so` from the card's DRM driver name. Forcing
`GBM_BACKEND=dri` skips this step. The EGL-facing device name remains
`drm`. The default VKMS card can be disabled for a display VM by adding
`vkms.create_default_dev=0` to the Guest command line. Select the Hosted
card by its DRM name if both are present.

## Contract

Use a DRM primary node with modesetting privileges. Request the advertised
resolution and `GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING`. The owner
supplies an opaque linear XRGB8888 or ARGB8888 primary with a fixed pitch.
The backend accepts an explicit linear modifier and supports
`gbm_bo_create`, `gbm_bo_create_with_modifiers2` and GBM EGL window
surfaces with scanout usage. An allocation without the scanout flag goes
to the existing DRI provider. Modifier-only calls without usage flags do
not establish scanout intent.

The [DRM allocation ioctl](../../abi/hosted-drm.h) gives the backend a
real GEM handle. PRIME exports the same allocation for DRI import.
The handle returned by GBM belongs to the GBM object. Do not close it
separately. An exported fd, KMS framebuffer, added GPU reference or
another PRIME import can independently keep the allocation alive.
An exhausted pool returns `ENOSPC`. Return the old front buffer to the
GBM surface only after its replacement's DRM flip completion.

No compositor patches are needed by the [EGL test](../../tests/gpu/dmabuf/).
The current path has one primary plane and one active KGSL client. It
does not add CPU-mappable scanout, cursor planes, direct scanout of
arbitrary client buffers or a window system for the Guest. The Android
consumer is a separate NDK component. The visible smoke test requires
API 36 or newer.
