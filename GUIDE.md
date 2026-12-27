# Installation guide

*[En español](GUIA.md)*

Time: about 2 hours, mostly waiting. Read the whole guide once before you start.

The programs speak Spanish. The exact text you will see is in **bold**, with its meaning next to it.

## Before you start

**You need:**
- An **SM-X200 with 4 GB of RAM**. Check it in Settings > About tablet and Device care > Memory.
- A PC with Windows 10 or 11 and about **25 GB free**.
- A **USB data cable**, plugged straight into the PC, no hub.
- The battery at **50 % or more**.

**Download:**
1. The **[WINSOC zip](https://github.com/Lorito777/winsoc/releases/latest)**. Extract all of it.
2. The **official SM-X200 firmware**, from **[SamFW](https://samfw.com/firmware/SM-X200)**: pick your region and download version `X200XXS6DYG6`. We tested the Colombian one (**[COO](https://samfw.com/firmware/SM-X200/COO)**), but you don't need that region: what matters is the version. The Chinese one (`X200ZCS...`) is different and has not been tested. Extract the zip. Keep it: you also need it to go back to Android. If SamFW is down, [Bifrost](https://github.com/zacharee/Bifrost) downloads it from Samsung's servers.
3. The **[Samsung USB drivers](https://developer.samsung.com/galaxy/others/android-usb-driver-for-windows)**, from Samsung, and **Odin** for Windows. You don't need a special or patched version. Samsung never released Odin to the public, so there is no official page: get it from a source you trust.
4. The **[Windows 11 ISO for ARM64](https://www.microsoft.com/software-download/windows11arm64)**, from Microsoft. The normal one (x64) will not work.

**Back up everything** on the tablet. It will be erased.

---

## Step 1. Unlock the bootloader

> This wipes the tablet and trips Knox forever.

1. Settings > About tablet > Software information: tap "Build number" **7 times**.
2. Settings > Developer options: turn on **OEM unlocking**. If it is missing, connect to the internet and check again after a few days.
3. Turn the tablet off. Hold **Vol+ and Vol-** together and plug in the cable to the PC.
4. On the warning screen, **hold Vol+** until it asks, and confirm the unlock.
5. When Android boots, connect it to the internet, go back to Developer options and check that **OEM unlocking** is still on.

From now on you will see a warning at every boot. That is normal.

**Never relock the bootloader while WINSOC is installed.** You could brick the tablet.

## Step 2. Use the tested firmware

If Settings > Software information already says `X200XXS6DYG6`, go to step 3.

If it says something else, flash the official firmware with Odin: **BL**, **AP** and **CSC**, each in its own slot. Samsung does not allow going back to an older security version, so if Odin rejects it, do not insist: your version has not been tested yet.

## Step 3. Build the WINSOC file

1. Open the `1_odin` folder.
2. Open another window (**Win + E**) in the folder where you extracted the firmware, and put them side by side.
3. Drag the big file (about 9 GB) that starts with **`AP_X200`** and drop it **on top of `ARMAR_ARCHIVO_ODIN.bat`**, not on the empty area. You don't have to type anything. If Windows starts copying the file, cancel and try again.
4. It must say **"Version conocida"** (known version) and **"LISTO"** (done). `WINSOC_AP.tar` appears.

If it says **"NO SE PUDO"** (it failed), the reason is right there. Do not continue without that file.

## Step 4. Flash

1. Turn the tablet off. **Vol+ and Vol-**, plug in the cable, then **Vol+** to continue: download mode.
2. Open Odin and put `WINSOC_AP.tar` in **AP** (not the 9 GB `AP_X200...`). **BL, CP, CSC and USERDATA stay empty.**
3. In Options, **Re-Partition must be UNCHECKED**.
4. **Start**, and wait for the green **PASS**.

The tablet reboots into the **Taller WINSOC** (the install workshop). It must say **CONECTADA AL PC** (connected to the PC) in green.

> If the tablet **already had WINSOC**, it boots the old Windows instead. Turn it off, leave it plugged into the PC and hold **Vol+ and Power** until the workshop appears.

| If you see... | Do this |
|---|---|
| **"Conecta la tablet al PC"** (connect the tablet to the PC) | Try another port or cable. It must be a data cable |
| **"No se puede instalar en esta tablet"** (cannot install on this tablet) | Read the reason. Nothing was changed: you can go back to Android |
| **"Falta..."** (missing) some file | Flash the full official firmware (step 2) and try again |

## Step 5. Install Windows

1. In the `2_instalador` folder, right-click **`INSTALAR_WINSOC.bat`** > **Run as administrator**.
2. Choose the Windows ARM64 ISO.
3. Check that it shows **"WINSOC eMMC-userdata"**, then type **SI** (yes, in capitals) and press Enter.
4. Wait for **LISTO** (done). It can take 10 to 40 minutes. **Do not unplug the cable.**

If Windows offers to **format a disk**, say **no** and close that window.

If something fails halfway, run the same file again. It starts over with no problem. It works from Windows 10, but if it complains at the drivers step, use a PC with Windows 11.

## Step 6. First boot

1. Unplug the cable. The tablet turns itself off. Turn it on with Power.
2. Wait. **This part is slow** because the GPU is still off. "Just a moment..." can last 20 minutes. All of step 6 took about 25 minutes in our test.
3. Choose language, keyboard and your name. If it asks for a network, tap **"I don't have internet"**.
4. On the desktop, **don't touch anything** for a couple of minutes. A notice appears and it restarts by itself.
5. When it comes back it is smooth, with WiFi, Bluetooth and sound.

## Step 7. Check

1. Open **"WINSOC - chequeo"** (check) on the desktop and wait a minute. Everything must be green and end with **"Todo bien"** (all good).
2. Open **"WiFi - mis redes"** (my networks) and connect. Only **2.4 GHz** networks appear. It has to be WPA2. The WiFi menu that comes with Windows stays empty: that is normal, use this one.
3. The clock corrects itself after a few minutes online. If it is off by hours, change the time zone in Settings > Time & language.

### Recommended: smooth YouTube

YouTube sometimes sends video in **AV1**, which this chip cannot decode. Install the **[enhanced-h264ify](https://chromewebstore.google.com/detail/enhanced-h264ify/omkfmpieigblcllmkgbflkikinpkodlk)** extension in Edge and leave **only "Block AV1"** checked. Uncheck the rest.

---

## Daily use

- **Charging while off:** plug it in and you will see the percentage. A short press on Power shows it again; Power for 2 seconds boots Windows.
- **Hot battery:** at 50 °C it stops charging, and it resumes below 47. That is not a fault.
- **microSD:** insert and remove it **with the tablet off**. If Windows is running it may not appear. For now it is read-only: you can open and copy what is on it, but not save to it.
- **Windows updates:** you are asked before they download. After a big update the first boot may be slow; restart once.
- **WiFi password:** it is stored encrypted on the tablet. Copying the file to another device is useless, but a program already running on the tablet could read it.

## Common problems

| What happens | What to do |
|---|---|
| "Just a moment..." and it restarts over and over | Enter the workshop and run `ARREGLAR_PRIMER_ARRANQUE.bat` |
| No WiFi, Bluetooth or sound | Enter the workshop and run `COMPLETAR_INSTALACION.bat` |
| Touch doesn't respond | Same: `COMPLETAR_INSTALACION.bat` |
| Brightness goes up and down by itself | Turn **Energy saver** off and on in the quick panel, next to the clock |
| The microSD doesn't appear | Turn the tablet off, insert it and turn it on again |
| It doesn't charge | Look at the temperature in the check. If it is normal, try another cable |
| It doesn't turn on | Hold Power and Vol- for 20 seconds. If nothing changes, leave it charging for a while |

**Entering the workshop by hand:** with the tablet off and plugged into the PC, hold **Vol+ and Power** until it appears. Run those files on the PC, as administrator.

If you ask for help, send a photo of the check. **Do not post** `wifid_log.txt`: it contains the names of your neighbours' networks.

## Updating from 1.0

It keeps Windows and your files, and it takes a couple of minutes. Do it with the battery at 50% or more.

1. Extract the 1.1 zip into a new folder.
2. With the tablet off and plugged into the PC, hold **Vol+ and Power** until the workshop appears. Wait for **CONECTADA AL PC** (connected) in green.
3. In `2_instalador`, right-click **`ACTUALIZAR_DE_1.0_A_1.1.bat`** > **Run as administrator**.
4. When it says **DONE**, unplug the cable and turn the tablet on.

If something gets worse, enter the workshop again and run `VOLVER_A_1.0.bat`. There is no need to flash anything with Odin.

## Going back to Android

1. Enter download mode.
2. In Odin, load the full official firmware: **BL**, **AP** and **CSC** (the one that says `CSC`, not `HOME_CSC`).
3. **Start**. It erases Windows and leaves the tablet like new.
4. Once Android boots fine, and only then, you may relock the bootloader if you want. Knox does not come back.
