# TCL Flip 2 (T408DL) KISO-06 kernel source baseline

Source-only sanitized local release. Original source history consisted of
4cb168ae014506925e20ca01e2dd67cbfb361c4f ("Initial commit") and
9c74a4400a410c7b91dda8fd9c1b3c16eb67af76 ("First Commit"), the
stock-buildable baseline. Those snapshots were recreated without the
inherited private test key rather than importing unsafe Git history.
The original repository and history are untouched. No boot images,
device partition or proprietary runtime firmware dumps, keys or build
outputs are newly included. Existing upstream vendor source and its
firmware-related source headers/prebuilt tools remain unchanged.

The source delta incorporates reconstructed main and cover SPI display
transport and panel drivers, AW2027 lighting, SN7326 matrix keypad,
and earlier board-specific stability changes. The source used in
validated builds differs from the working-tree copy for lcd_spi.c:
the exact output-local lcd_spi.c and lcd_spi.h files are incorporated
here, with the same content used by ARM32 and ARM64.

## Source and historical build references

| Component | SHA-256 |
|---|---|
| lcd_spi.c | accce0b8c58062f42eae9d9100f529fabbb3ea980e94951a1ca673f2de19af50 |
| lcd_spi.h | ba460fa602981c08a101e9aee02c29559f9d91cb3232d450975cb50bfd079da4 |
| ARM32 effective configuration | c08635834f0a837df840e9569ebf5c1c8bcf1edca682dc89fa49015478ccf6e1 |
| ARM32 historical zImage | 41e1b05c6b8272a9114c0936015f2533f7245d65dc50682b0c2b62a0e51527be |
| ARM64 effective configuration (separate branch) | 5d2d1c573db91a6c2d58773e144306602ffc7e9ff27da1a69df24401c1fbc8f7 |
| ARM64 historical Image.gz | 7891b94819511c9dbff32fa927aa70b89268f69002b5bf4b5f3634645d624693 |

Historical toolchain: Android clang 11.0.1 (r383902, Android build 6443078,
LLVM revision b397f81060ce6d701042b782172ed13bee898b79), LLD 11.0.1.
ARM32 cross toolchain Android GCC 4.9 (arm-linux-androideabi-);
ARM64 aarch64-linux-gnu binutils.

ARM32 build target:
```sh
make O=out-arm32 ARCH=arm CC=clang LD=ld.lld \
  CROSS_COMPILE=arm-linux-androideabi- CLANG_TRIPLE=arm-linux-gnueabi \
  t408dl_kiso06_defconfig
make O=out-arm32 ARCH=arm CC=clang LD=ld.lld \
  CROSS_COMPILE=arm-linux-androideabi- CLANG_TRIPLE=arm-linux-gnueabi \
  -j"$(nproc)" vmlinux zImage
```
For arm64 branch, use ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
and t408dl_kiso06_defconfig from arch/arm64/configs; build Image.gz.
Use the supplied historical compiler/toolchain in PATH. These commands
describe kernel compilation only: stock-compatible boot image packaging
and original DT table/DTBO are separate from this source-only release.
No bit-for-bit rebuild is claimed: commit metadata/LOCALVERSION_AUTO,
build timestamps, host tools and build environment affect kernel output.

## Hardware-validation scope

ARM32: main and cover LCDs physically tested; exterior RGB/checkerboard
output verified; all 23 matrix keys physical press/release verified;
OrangeFox rendering, physical navigation, haptics and root ADB observed.
ARM64: same drivers; existing stock board DT table and ARM32 recovery
userspace booted, native AArch64 executable ran; keypad navigation, both
display panels and root ADB observed. Read-only partition discovery and
reads passed; protected mount probing encountered SELinux policy
restrictions. Charging, stock Android private hardware ioctl ABI,
connectivity, camera, other peripherals, full native recovery and actual
backup/restore operations require further qualification. No XZ variant
is part of this baseline.

This release captures previously built source and exact effective
configurations; it does not claim a fresh post-commit build.
