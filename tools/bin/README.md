Statically linked aarch64 programs that the installer runs in Recovery. They are not modified.

- `sgdisk-aarch64` — gptfdisk, GPL-2.0, <https://sourceforge.net/projects/gptfdisk/> (NDK r21 build)
- `tar-aarch64` — GNU tar 1.35, GPL-3.0-or-later, <https://ftp.gnu.org/gnu/tar/tar-1.35.tar.xz> (`--disable-nls --without-selinux --without-posix-acls --with-xattrs`, `LDFLAGS=-static`)
- `zstd-aarch64` — `zstd-decompress` from zstd 1.5.7, BSD-3-Clause / GPL-2.0, <https://github.com/facebook/zstd/releases/tag/v1.5.7>
