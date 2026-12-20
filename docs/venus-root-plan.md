# Venus iOS root: why the hand-built root stops at dyld, and the build that fixes it

Status: written 2026-10-30 after the first verified XNU run on `venus` reached
BSD userland. This document is the concrete next step for whoever continues:
it is a **root-image/staging** problem, not a kernel or board problem.

## What already works

See `NOTES.md` (sections from 2026-10-30). Short version:

- `fastboot boot` a v3 boot image whose kernel is the shim
  (`/tmp/xiaomi-ios-research/venus-handoff2/shim-v3-small.img`, 1.6 MiB), with
  `vendor_boot_b` holding a minimal stored-DEFLATE vendor ramdisk that carries
  the SWEETXNU payload (`tools/mkminimalvendorboot.py`).
- ABL hands that vendor ramdisk to the shim as `/chosen` initrd, the shim
  inflates it, finds `SWEETXNU`, and jumps to XNU.
- With the **public** arm64 SWEET kernel binary-patched at the EL1 physical
  timer write (`venus-public-0136-probe/out3/SWEETXNU.payload`) the kernel runs
  to `BSD root` and `execve("/sbin/launchd")`.
- `userdata` currently holds a 16.84 GB bare **HFSX** root built on macOS with
  decmpfs expanded (`/tmp/ios-root2-bare.simg`, see NOTES section
  "Expanded root image rebuild").

## The exact remaining failure

```
dyld: Library not loaded: /usr/lib/libSystem.B.dylib
  Referenced from: /sbin/launchd
  Reason: tried: '/usr/lib/libSystem.B.dylib' (no such file),
          '/var/db/dyld/...' (no such file, no dyld cache)
panic(cpu 0 caller ...): Process 1 exec of /sbin/launchd failed, errno 45
```

On iOS, `libSystem.B.dylib` and every other system dylib live **only inside the
dyld shared cache**. Our macOS-built root has the cache files copied from the
mounted IPSW image, but not the layout the SWEET kernel expects:

- the real pipeline makes the cache available where `ignition_level=1` looks,
  i.e. `/System/Library/Caches/com.apple.dyld`, by **hard-linking the SystemOS
  cryptex's `dyld_shared_cache_arm64*`** (see `tools/mkiosroot.sh` header);
- it also writes `/private/var/keybags/systembag.kb`, the plain-plist system
  keybag, plus the launchd/DataMigration tweaks from
  `tools/sweet-root-tweaks.py`;
- everything must be **uncompressed** in the HFS+ image (`apfs-fuse` decompresses
  on read, which is exactly what a macOS `rsync`/`cp` copy does not guarantee:
  `cp`/`ditto`/`tar` preserve the decmpfs attribute, plain `rsync` does not).

A macOS-only rebuild can expand decmpfs (done) but cannot reproduce the cryptex
layout, because the IPSW images must be read through `apfs-fuse`, which is
Linux-only here.

## The build that produces a correct venus root (Linux machine)

Prerequisites (Debian/Kali example):

```
sudo apt install curl python3 apfs-fuse hfsplus-tools rsync \
                 android-sdk-libsparse-utils fastboot adb
# ~40 GB free disk
```

Then, from the repo root on the Linux machine:

```
# 1. (optional) reuse the IPSW disk images already downloaded on the Mac:
#    copy these four files into research/ipsw/iPhone10_3-20H392/
#      087-86593-047.dmg   (Cryptex1,SystemOS)
#      087-86698-044.dmg   (OS rootfs)
#      087-86715-047.dmg   (AppOS)
#      BuildManifest.plist
#    from /tmp/xiaomi-ios-research/ipsw-iPhone10_3-20H392/ ; otherwise the
#    script downloads them itself.

# 2. build the root, apply sweet tweaks, make the sparse image and (after it
#    asks) flash userdata.  Answer "yes" only when the phone is in fastboot.
tools/build-ios-root.sh
```

What the script does, step by step (so it can be run by hand if needed):

1. fetch the three IPSW images into `research/ipsw/iPhone10,3-20H392/`;
2. `tools/mkiosroot.sh OS.dmg SYSTEMOS.dmg APPOS.dmg research/ios-root/ios16-root.img 16G`
   - `mkfs.hfsplus -s -J -v iOSRoot` (case-sensitive, journaled);
   - `apfs-fuse` mount the three images and `rsync -aH` them in as root
     (expanded, hard links and owners preserved);
   - hard-link the SystemOS cryptex shared cache into
     `/System/Library/Caches/com.apple.dyld`, write the system keybag,
     `fsck.hfsplus` twice;
3. `tools/sweet-root-tweaks.py` (Setup skipped, activation, no baseband daemon,
   ByHost migration marker) and `tools/sweet-root-install.sh` (programs and
   `sweet-userland/lib`);
4. `img2simg research/ios-root/ios16-root.img research/ios-root/ios16-root.simg`;
5. flash: `fastboot -S 512M flash userdata research/ios-root/ios16-root.simg`.

## Then boot venus with that root

On this Mac (or any host with adb/fastboot), the payload side is already built:

```
fastboot flash vendor_boot_b /tmp/xiaomi-ios-research/venus-handoff2/vendor_boot-payload0136.img
fastboot reboot bootloader
fastboot set_active b
fastboot boot /tmp/xiaomi-ios-research/venus-handoff2/shim-v3-small.img
```

Expected log progression to look for on screen:

```
BSD root: ufsroot0 ...
hfs: mounted ... on device b(1, 0)
launchd: attempting to load /sbin/launchd
... no decmpfs errors, no dyld "Library not loaded" ...
```

If launchd runs, the next milestones are the ones `docs/apollo-notes.md`
records for apollo: first-boot DataMigration (hours, plugged in), lock screen,
then backboardd/SpringBoard. All of that is userland/root work again.

## Open kernel question (parallel track)

`kernel.development.venus` (`/tmp/xiaomi-ios-research/apollo-latest/`, built
from the local series, contains `sweetamfistate` / `sweetinject` and the AMFI
0x5a handler that dyld needs) currently **black-screens and resets**, and its
`/pram` log region reads back all zeros. Before it can replace the public
kernel we need to find out where it dies (candidates: payload/ADT mismatch, a
patch that assumes apollo hardware state, or console init failing before the
first printf). It is the better kernel for the dyld stage, so it is worth the
investigation once the root below is correct.

## Restore paths

- Official Lineage `vendor_boot_b`: `fastboot flash vendor_boot_b
  /tmp/xiaomi-ios-research/lineage-b/vendor_boot_b.img`
  (sha256 `a8a46e52…`).
- Android `userdata` is already gone (it holds the iOS root since 2026-10-29);
  this is documented in `NOTES.md`.

## Which kernel the dyld stage needs (evidence, 2026-10-30)

- The local patch series contains **no** `dyld_shared_cache`/subcache patch
  (only `vm_shared_region` references in the crash-log and sampler patches), so
  vanilla XNU is expected to handle iOS 16 split caches; the failure is most
  likely that the cache is not where the SWEET root layout puts it, or that the
  hand-built root's copy is not the cryptex hard link the kernel maps.
- The **public** SWEET kernel prints to the framebuffer and reaches launchd,
  and the venus build of the local series contains the AMFI 0x5a handler
  (`sweetamfistate`) that dyld asks for. Both kernels carry the framebuffer
  console (`sweetfb` strings and the `0xe2a00000` base are present in both).
- Therefore: fix the root first (this document). If dyld still reports
  `no dyld cache` with a correct cryptex layout, the next suspect is the
  public kernel's shared-region handling and the venus kernel becomes
  mandatory - which means finding out where that kernel dies before its first
  printf (its `/pram` region reads back all zeros, so the death is before
  debug-log init).
