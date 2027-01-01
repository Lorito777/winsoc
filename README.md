# WINSOC: Windows 11 on the Samsung Galaxy Tab A8 (SM-X200)

*[Léelo en español](LEEME.md)*

Windows 11 ARM64 running natively on the tablet, with no virtual machine and no microSD. Unisoc T618, 4 GB of RAM.

<p align="center">
  <img src="https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/unisoc_t618.jpg" alt="Task Manager showing the Unisoc T618"><br>
  <sub>Windows 11 on the tablet, with the Unisoc T618</sub>
</p>

> **Read this before you touch anything**
> - Installing WINSOC **erases your data and Android**. You can go back to Android with the official firmware.
> - Unlocking the bootloader voids the warranty and **Knox never comes back**, not even if you return to Android.
> - **Never relock the bootloader** while WINSOC is installed. You could brick the tablet.
> - Windows runs in **test signing mode**: it accepts test-signed drivers, so it is less protected. Some anti-cheat games and banking apps may not open.
> - This is a hobby project. **Use it at your own risk**: we take no responsibility for tablets, batteries or data.
> - Don't leave the tablet charging unattended, especially with an old or swollen battery.

## Download

WINSOC v1.2: https://github.com/Lorito777/winsoc

Then follow the **[step-by-step guide](GUIDE.md)**. Already on 1.0 or 1.1? **This version is a clean install**: [back up your files first](GUIDE.md#if-you-already-have-winsoc).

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
| USB: mice, keyboards, flash drives and SSDs, hubs, USB microphones, wired Xbox 360 controller, Arduino, phones | Yes |
| HDMI capture card with OBS | Yes, at 720p |
| USB headphones and speakers | Yes, plugged in directly. Choppy through a hub |
| Automatic rotation | Yes. It may not work if you turned the tablet on with the charger plugged in |
| Battery, charging and temperature cutoff | Yes |
| USB PD fast charging (9 V, about 14 W) | Yes. Tested with one Samsung 25 W charger |
| Warnings before USB runs out of power | Yes |
| Boot menu | Yes |
| Charging while off, with percentage | Yes |
| microSD | Yes, read-only; insert it with the tablet off |
| Hardware H.264 and VP9 video up to 1080p | Yes, in Edge |
| AV1 and 4K video | Partial, decoded by the CPU, may be slow |
| Built-in microphone, headphone jack, cameras, GPS | No |
| Using USB and charging at the same time | No |
| Sleep and hibernation | No |

<p align="center">
  <img src="https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/usb_teclado_y_ssd.jpg" alt="The tablet with a hub, a keyboard and an SSD connected"><br>
  <sub>Dec 31, 2026 - OTG working</sub>
</p>

<p align="center">
  <img src="https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/portero_de_energia.jpg" alt="WINSOC Power Guard warning"><br>
  <sub>WINSOC Power Guard, here in Spanish</sub>
</p>

**Why a doorman?** Whatever you plug into USB runs on the tablet's battery. When the battery is weak, a disk or a capture card can shut the tablet down without warning. To prevent that, the driver cuts USB power in time. Power Guard is the doorman of that port: it checks the voltage every few seconds and warns you before the cut, so you have time to save.

The CPU runs at the speed the bootloader leaves it at, between 1.2 and 1.5 GHz. That is on purpose: **this project does not touch the CPU regulators, voltages or clocks.**

## Source code

| Where | What |
|---|---|
| [`fuentes/`](https://github.com/Lorito777/winsoc/tree/main/fuentes) | UEFI, Windows drivers, WiFi program, install workshop and tools |
| [vsp-del-diablo](https://github.com/Lorito777/vsp-del-diablo/tree/pulido-22dic) | GPU driver (GPL-2.0), Mesa patches and the hardware video decoder |

The programs speak English and Spanish. Code comments are in Spanish.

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
- **[Tabler Icons](https://tabler.io/icons)** and **[Phosphor Icons](https://phosphoricons.com)** (MIT): the icons of the power warnings.

Made with help from Claude, by Anthropic. The full story, mistakes included, is in **[HISTORIA.md](HISTORIA.md)** (Spanish).

Not affiliated with Samsung, Microsoft, Unisoc or Arm. Windows needs its own license.
