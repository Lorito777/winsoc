# WINSOC: Windows 11 on the Samsung Galaxy Tab A8 (SM-X200)

*[Léelo en español](LEEME.md)*

Windows 11 ARM64 running natively on the tablet, with no virtual machine and no microSD. Unisoc T618, 4 GB of RAM.

> **Read this before you touch anything**
> - Installing WINSOC **erases your data and Android**. You can go back to Android with the official firmware.
> - Unlocking the bootloader voids the warranty and **Knox never comes back**, not even if you return to Android.
> - **Never relock the bootloader** while WINSOC is installed. You could brick the tablet.
> - Windows runs in **test signing mode**: it accepts test-signed drivers, so it is less protected. Some anti-cheat games and banking apps may not open.
> - This is a hobby project. **Use it at your own risk**: we take no responsibility for tablets, batteries or data.
> - Don't leave the tablet charging unattended, especially with an old or swollen battery.

## Download

**[WINSOC v1.1 (zip)](https://github.com/Lorito777/winsoc/releases/latest/download/WINSOC_SM-X200.zip)**, 91 MB

SHA-256: `b7d2c309096aee5139bf9d43202d65bd69b8aeb6bcb6e017bd18ff8f589499aa`

Then follow the **[step-by-step guide](GUIDE.md)**. Already on 1.0? You can [update without reinstalling Windows](GUIDE.md#updating-from-10).

## Will it work on my tablet?

| Model | Supported? |
|---|---|
| SM-X200 (WiFi), 4 GB of RAM | **Yes**, with Himax or Focaltech touch (detected automatically) |
| SM-X200 with Novatek touch | Not yet. The workshop tells you before anything is erased |
| SM-X200, 3 GB of RAM | No. The installer rejects it |
| SM-X205 (LTE) | No. The installer rejects it |
| Other Tab A8 models | No |

Tested firmware: **X200XXS6DYG6** (Android 14).

## What works

| | |
|---|---|
| Display, brightness and 10-point touch | Yes |
| Mali-G52 GPU: desktop and Direct3D 10.1 | Yes |
| 2.4 GHz WiFi (WPA2) and Bluetooth | Yes |
| Speakers | Yes |
| Battery, charging and temperature cutoff | Yes |
| Charging while off, with percentage | Yes |
| microSD | Yes, read-only; insert it with the tablet off |
| Hardware H.264 and VP9 video up to 1080p | Yes, in Edge |
| AV1 and 4K video | Partial, decoded by the CPU, may be slow |
| Microphone, headphones, cameras, sensors | No |
| USB port in Windows: OTG, flash drives, USB keyboards and mice | No, charging only |
| Sleep and hibernation | No |

The CPU runs at the speed the bootloader leaves it at, between 1.2 and 1.5 GHz. That is on purpose: **this project does not touch regulators, voltages or CPU clocks.**

## Source code

| Where | What |
|---|---|
| [`fuentes/`](fuentes) | UEFI, Windows drivers, WiFi program, install workshop and tools |
| [vsp-del-diablo](https://github.com/Lorito777/vsp-del-diablo/tree/pulido-22dic) | GPU driver (GPL-2.0), Mesa patches and the hardware video decoder |

Comments and on-screen messages are in Spanish.

## What is NOT in this repository

No Samsung firmware or data. What is needed comes from two places:
- the **official firmware you download yourself**, which a small program uses to build the Odin file;
- **your own tablet**, whose WiFi, sound and touch files are copied during installation.

There is no modified `vbmeta` either. On this tablet that causes a boot loop.

## License

[GPL-2.0](LICENSE) for WINSOC's own code, except for the parts based on other projects, which keep their original license: the microSD and basic display drivers (MS-PL) and the UEFI (BSD-2-Clause-Patent).

## Credits

- **[gahingwoo/wddm-mali](https://github.com/gahingwoo/wddm-mali)** (GPL-2.0): the GPU driver was born there. Without that work there would be no Direct3D.
- **[Mesa](https://mesa3d.org)** (MIT): Panfrost and the rendering side.
- **[TianoCore edk2](https://github.com/tianocore/edk2)** (BSD-2-Clause-Patent): the base of the UEFI.
- **Samsung's kernel for the SM-X200** (GPL-2.0): the most honest documentation there is for this hardware.
- **Microsoft's driver samples** (MS-PL): base of the basic display and microSD drivers.
- **[libvpx](https://chromium.googlesource.com/webm/libvpx)** and **FFmpeg**: references used to verify video frame by frame.
- **BusyBox** (GPL-2.0): the minimal system inside the install workshop.

Made with help from Claude, by Anthropic. The full story, mistakes included, is in **[HISTORIA.md](HISTORIA.md)** (Spanish).

Not affiliated with Samsung, Microsoft, Unisoc or Arm. Windows needs its own license.
