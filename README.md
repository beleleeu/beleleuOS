# beleleuOS — macOS-inspired Linux distro (starter)

beleleuOS is a tiny, experimental Linux distribution project with a macOS-inspired
design direction. It is **not macOS**, does not contain Apple's proprietary
system components, and does not use Apple's copyrighted wallpapers, icons, fonts,
or branding.

The first milestone is a bootable Linux kernel + BusyBox shell. This starter
builds those components from source inside your Linux build VM. Ubuntu/Debian
may be used as the *build environment only*; beleleuOS itself is not based on them.

## Design direction

- Clean desktop with a top panel and dock-like launcher (planned)
- Soft rounded windows and restrained colors (planned)
- Original beleleuOS branding and artwork (use your own assets)
- Linux kernel and open-source userland

## Requirements

- Windows host; VirtualBox or another VM program
- Linux build VM (Ubuntu/Debian is just the workshop)
- Suggested VM: 4 CPU cores, 6–8 GB RAM, 60 GB dynamically allocated disk
- Internet inside the VM

## 1. Install build tools in the build VM

```bash
sudo apt update
sudo apt install -y build-essential bc bison flex libssl-dev libelf-dev \
  cpio gzip wget xz-utils qemu-system-x86 perl
```

## 2. Build beleleuOS

Copy this folder into the build VM, then run:

```bash
cd beleleuOS
chmod +x build.sh
./build.sh
```

The script downloads source code for Linux and BusyBox, compiles them, and
creates `out/initramfs.cpio.gz`.

## 3. Test it

```bash
./run-qemu.sh
```

QEMU starts beleleuOS in a virtual machine. Type `poweroff` or press `Ctrl+A`,
then `X` to exit QEMU.

## Current status

This is a **minimal bootable starter**, not a finished graphical distribution.
It currently has a Linux kernel, BusyBox tools, and a shell. A graphical
macOS-inspired desktop, installer, package manager, and update system are
future milestones.

## Next milestones

1. Add networking and useful command-line tools.
2. Add a package format and package manager.
3. Add a graphical stack (Wayland + a desktop shell, or KDE Plasma).
4. Design an original dock, top bar, icons, and theme.
5. Build a bootable ISO and installer.
6. Test on QEMU before trying any physical hardware.
