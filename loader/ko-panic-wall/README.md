# panic_wall

This is a temporary host-side triage module, not a production safety
mechanism.

It puts a kprobe on the host kernel's `panic()` symbol. The first panic is
logged, `dump_stack()` is emitted, and the probe returns to `panic()`'s
caller instead of entering panic. The Oops/BUG report that called panic has
already been printed by the host kernel before that point.

The hook is a one-shot *return* and a permanent *block* after that:

- the first panic returns to its caller after logging and dumping the stack;
- the firewall latches as tripped;
- any later panic, including a second panic on the same or another CPU, is
  held forever inside the hook instead of being allowed into panic's reboot
  path.

The module remains armed (`armed=1`) until the operator changes the
parameter. The tripped latch is reset only by rebooting/reloading the
module. This is intentional: a second panic must not trigger an
uncontrolled reset while the source is being fixed. A deliberate reboot
must be requested by the operator; if the held CPU blocks the normal reboot
path, use the device's normal manual reset.

It cannot help with a pure Oops that never calls panic, a watchdog bite, or
a hardware reset. When the host is configured with `panic_on_oops=1`, an
Oops that calls panic will go through this hook, which is useful because
the Oops report is already in the log. The panic's own final message,
panic notifiers and reboot are skipped; only the format string and a stack
dump are added by the hook.

Build:

```sh
make -C loader/ko-panic-wall \
    KDIR=/root/hosted-work/ddk/staged-ko-kdir-headers-6.1.166 \
    LLVM=-18
```

Load and triage:

```sh
adb shell su -c 'insmod /data/local/tmp/panic_wall.ko'
adb shell su -c 'dmesg | tail -200'
# run the guest test
adb shell su -c 'dmesg | tail -400'
# re-arm only if needed (host must still be alive)
adb shell su -c 'echo 0 > /sys/module/panic_wall/parameters/armed'  # disarm before an intentional panic
```

After recording the stack, fix the guest, and reboot the device explicitly.
Do not leave the host running after a returned panic as a normal state.
