# Live USB (KST-176)

Kestrel runs from a USB stick on a real computer. Nothing is installed on
the computer: its disks are not changed, its start loader stays as it is.

    sudo tools/usb/write.sh              # builds the image and writes it onto the stick
    sudo tools/usb/write.sh --build-only # or: only build (tools/usb/build-usb.sh)

Start the computer with its one-time boot menu (F12 on Dell, Esc then F9
on HP, F11/F12/Esc on others) and choose the stick. It starts in both
modes: "UEFI" (Secure Boot can stay on) and "Legacy"/BIOS (computers set to
legacy boot; partition 3 holds GRUB for BIOS, tools/usb/biosboot.py puts it
there without root).

## What is on the stick
| Partition | Content |
|---|---|
| 1 (32 MB, EFI) | the distributor's signed start loader ("shim" and GRUB) and a short `grub.cfg` |
| 2 (1 GB, Kestrel) | Kestrel's disk as in the VM (`/system`, `/programs`, `/users`) plus `/boot` with the kernel and the start RAM disk |

Files saved in Kestrel stay on the stick (`/users`), as on the VM disk.
Everything else on the stick is replaced by `write.sh`; it accepts USB
sticks only and asks for `ERASE`.

## How it starts
1. The firmware trusts the distributor's signed start loader, so its
   signature check passes with Secure Boot on.
2. GRUB starts the distributor's signed kernel (the one installed on the
   computer that built the stick: `/boot/vmlinuz-<version>`); its
   signature is trusted too.
3. The start RAM disk holds one small static program, `tools/usb/init.c`,
   and the drivers the kernel keeps outside itself (USB stick, sound,
   wireless) with the firmware files of the graphics chip. It loads
   them, finds the Kestrel partition, enters it and starts
   `/system/kestrel`, which is then process 1, as on any Kestrel disk.
   The start RAM disk's memory is given back.

## Drivers for any computer
The stick carries every input driver (PS/2, I2C and SMBus touchpads, USB
mice and keyboards), the buses they sit on (Intel LPSS, I2C, pin
controllers), USB disks and USB network adapters. tools/usb/hwdrivers.py
puts them in the start RAM disk with modules.dep and modules.alias; the
start program (tools/usb/init.c) loads, in rounds, the drivers whose
hardware patterns match the devices in /sys, as udev does.

## Network
Kestrel keeps looking for a wired interface: a network cable, a USB
network adapter or a phone shared over USB (USB tethering; Android:
rndis_host / cdc_ncm, iPhone: ipheth). It configures it by DHCP and starts
over when it goes away.

Wi-Fi (KST-184): Settings > Network > Wi-Fi lists the networks in range,
Connect asks for the password (WPA2/WPA-Personal; for 802.1X networks such
as eduroam the user name and password, PEAP or TTLS with MSCHAPv2) and
Kestrel remembers it and joins again by itself. Without a cable the
joined network is used, with the same DHCP as a cable.
- The work is done by wpa_supplicant 2.11 (ports/wifi, linked statically
  with libnl and its own crypto): a system part in /system/lib like the
  kernel and its firmware, started by the runtime (runtime/net/wifi.c),
  not a program. Programs reach it only through `kestrel.net.wifi`
  (permission "settings").
- Remembered networks and passwords: /system/config/wifi/networks.conf.
  Like /system/config/users it is runtime-private: no program can open it,
  not even with fs:read:/. wpa_supplicant's messages: /system/logs/wifi.log.
- Drivers: iwlwifi with iwlmvm / iwldvm (Intel), the Wi-Fi drivers that
  match the computer's hardware, and the WPA2 encryption modules (ccm,
  cmac, aesni_intel), which the kernel would otherwise ask modprobe for.
  Firmware: Intel's only so far.
- Not yet: WPA3-only networks (SAE), WEP (refused: broken), checking the
  server certificate of 802.1X networks.
- Test: `KESTREL_WIFITEST=1 KESTREL_USB_OUT=build/usb-wifitest
  tools/usb/build-usb.sh` makes a VM image with two simulated radios
  (mac80211_hwsim) and a WPA2 access point "Kestrel Test" (hostapd,
  password geheim123) on the second; never for a stick.

## Touchpad and screen
- The stick loads the drivers of the laptop's touchpad and touch screen
  (I2C HID: `i2c-hid-acpi`, `hid-multitouch`) and of USB mice and
  keyboards (`usbhid`).
- Touchpad: one finger moves the pointer, a short tap clicks, a tap with
  two fingers or pressing the pad with two fingers is the right button,
  two fingers moved up or down scroll. A touch screen points where it is
  touched. (tests/platform/test_kms_input.c feeds Kestrel the touchpad's
  own events.)
- Settings > Display sets the size of everything on the screen. Automatic
  picks the biggest size that leaves a desktop of at least 1200x675 (150%
  on a 1920x1080 laptop: as big as a 1280x720 screen).
  - 125, 150, 175%: UI scaling. Kestrel draws at the screen's own pixels
    (gfx.h): every screen pixel stays a real 1x1 pixel, areas fill exact
    pixels, lines and frames stay one pixel thin, letters are Kestrel's own
    redrawn bigger with one-pixel strokes (bold: one pixel wider), small
    icons keep their exact pixels.
  - 200, 300%: every Kestrel pixel becomes an even 2x2 / 3x3 square.
  Nothing is smoothed. A new size needs Kestrel to start again; Settings
  does that itself (every program closes, the computer keeps running).
  The size is kept in /system/config/display. Windows that do not fit are
  moved (or made smaller) to fit above the taskbar.
  tests/gfx/test_scaled.c and tests/platform/test_kms_input.c check this.

## Limits
- The stick is tied to the kernel of the computer it was built on: the
  drivers must match that kernel. Build on the computer it will be used
  on (or set `KESTREL_KERNEL` and `KESTREL_MODULES_DIR`).
- The kernel is a distributor kernel, not the Kestrel kernel of the VM
  (`tools/vm/kernel.config`).
- Tested in a test VM with UEFI, with and without Secure Boot, from a USB
  device; the built-in keyboard, touchpad and Wi-Fi of a laptop still
  have to be tried on the real computer.
