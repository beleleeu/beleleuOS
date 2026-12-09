beleleuOS — macOS-inspired Linux distro (starter)

made with claude help

beleleuOS is a tiny, experimental Linux distribution project with a macOS-inspired
design direction. It is not macOS, does not contain Apple's proprietary
system components, and does not use Apple's copyrighted wallpapers, icons, fonts,
or branding.

The first milestone is a bootable Linux kernel + BusyBox shell. This starter
builds those components from source inside your Linux build VM. Ubuntu/Debian
may be used as the build environment only; beleleuOS itself is not based on them.

https://beleleuos-downloads.vercel.app/

Design direction

    Clean desktop with a top panel and dock-like launcher (planned)

    Soft rounded windows and restrained colors (planned)

    Original beleleuOS branding and artwork (use your own assets)

    Linux kernel and open-source userland

Requirements

    Windows host; VirtualBox or another VM program

    Linux build VM (Ubuntu/Debian is just the workshop)

    Suggested VM: 4 CPU cores, 6–8 GB RAM, 60 GB dynamically allocated disk

    Internet inside the VM

1. Install build tools in the build VM

sudo apt update
sudo apt install -y build-essential bc bison flex libssl-dev libelf-dev \
  cpio gzip wget xz-utils qemu-system-x86 perl

2. Build beleleuOS

Copy this folder into the build VM, then run:

cd beleleuOS
chmod +x build.sh
./build.sh

The script downloads source code for Linux and BusyBox, compiles them, and
creates out/initramfs.cpio.gz.
3. Test it

./run-qemu.sh

QEMU starts beleleuOS in a virtual machine. Type poweroff or press Ctrl+A,
then X to exit QEMU.
Current status

🎉 First beleleuOS boot successfully reached in QEMU.
Phase 1 — Basic System

    ✅ Linux kernel booting in QEMU

    ✅ BusyBox shell working

    ✅ Basic system initialization

Phase 2 — Core System

    ✅ User login

    ✅ User and group management

    ✅ Network initialization and DHCP

    ✅ Persistent ext4 storage

    ✅ Persistent /home

    ✅ Persistent /etc

    ✅ User creation and removal surviving reboots

Phase 3 — Graphical Environment

    ✅Choose and prepare the graphical system

    ✅Enable graphics support in the kernel

    ✅Get the first graphical output on screen

    ✅Start developing the beleleuOS desktop

Phase 4 — Desktop Design

    ✅Original dock and top panel

    ✅Windows, icons and themes

    ✅Desktop experience

Phase 5 — Applications

    ✅Package format and package manager

    ✅application compatibility

    ✅Explore Wine and Steam/Proton support

Phase 6 — Distribution

    ✅Build a bootable ISO

    ✅Create an installer

    Test on QEMU and physical hardware

Project progress

Current phase: Phase 6 — Graphical Environment

beleleuOS has completed its initial core system milestone. The next step is
bringing graphics to the system and creating its first visual interface.
